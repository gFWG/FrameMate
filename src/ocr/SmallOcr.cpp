#include "ocr/SmallOcr.h"

#include <QCryptographicHash>
#include <QFile>
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace myasr::ocr {
QByteArray verifyFile(const QString& path, qint64 bytes, const QByteArray& digest) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() != bytes)
        throw std::runtime_error("missing or incorrect size: " + path.toStdString());
    const auto data = file.readAll();
    if (data.size() != bytes || QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != digest)
        throw std::runtime_error("hash mismatch: " + path.toStdString());
    return data;
}

QStringList loadAlphabet(const QString& root) {
    const auto bytes = verifyFile(root + "/rec/inference.yml", 150579,
                                  "ab078671bb49f06228eadccd34f1bb501e157f7a047095ffb943ba81512c77d1");
    // This hash-pinned export contains only single Unicode scalars in a final
    // block sequence. Restrict parsing to that exact layout, including YAML ''.
    const auto rows = QString::fromUtf8(bytes).split('\n', Qt::SkipEmptyParts);
    const auto start = rows.indexOf("  character_dict:");
    if (start < 0) throw std::runtime_error("missing alphabet");
    QStringList chars{QString{}};
    for (auto i = start + 1; i < rows.size(); ++i) {
        auto item = rows[i].mid(4);
        if (item.startsWith(u'\'') && item.endsWith(u'\''))
            item = item.mid(1, item.size() - 2).replace("''", "'");
        if (!rows[i].startsWith("  - ") || item.toUcs4().size() != 1)
            throw std::runtime_error("unexpected character table encoding");
        chars.append(item);
    }
    if (chars.size() != 18709 ||
        QCryptographicHash::hash(chars.join("").toUtf8(), QCryptographicHash::Sha256).toHex() !=
            "42e8a0edc6ce53421aee16ff2c668b42d38a9e32a2b0056ffdcfaaeaf06f1b46")
        throw std::runtime_error("incorrect character order");
    chars.append(" ");
    return chars;
}

Recognition decodeCtc(std::span<const float> probabilities, int classes, const QStringList& alphabet) {
    if (classes != alphabet.size() || classes < 2 || probabilities.size() % classes)
        throw std::runtime_error("bad CTC dimensions");
    Recognition result;
    int previous = -1, count = 0;
    for (size_t i = 0; i < probabilities.size(); i += classes) {
        const auto row = probabilities.subspan(i, classes);
        int best = 0;
        for (int j = 0; j < classes; ++j) {
            if (!std::isfinite(row[j]) || row[j] < 0 || row[j] > 1.0001f)
                throw std::runtime_error("bad CTC probability");
            if (row[j] > row[best]) best = j;
        }
        if (best && best != previous) {
            result.text += alphabet[best];
            result.score += row[best];
            ++count;
        }
        previous = best;
    }
    if (count) result.score /= float(count);
    return result;
}

QString rejection(const std::vector<Line>& lines, QSize region) {
    if (lines.empty()) return "empty";
    const QRect bounds(QPoint(), region);
    QRect previous;
    for (const auto& line : lines) {
        if (line.clipped || !line.box.isValid() || !bounds.contains(line.box)) return "clipped";
        if (previous.isValid() && line.box.center().y() - previous.center().y() <
                                      std::min(previous.height(), line.box.height()) / 2)
            return "fragmented rows";
        previous = line.box;
        if (line.value.text.trimmed().isEmpty()) return "empty line";
        if (!std::isfinite(line.detection) || !std::isfinite(line.value.score) || line.detection < 0.45f ||
            line.value.score < 0.85f)
            return "low score";
    }
    return {};
}

namespace {
Ort::SessionOptions options() {
    Ort::SessionOptions opts;
    opts.SetIntraOpNumThreads(2);
    opts.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
    opts.AddConfigEntry("session.intra_op.allow_spinning", "0");
    return opts;
}

Ort::Value infer(Ort::Session& session, const cv::Mat& bgr, bool detect, int width) {
    const int plane = width * bgr.rows;
    std::vector<float> input(size_t(plane) * 3);
    const std::array<float, 3> mean{0.485f, 0.456f, 0.406f}, sd{0.229f, 0.224f, 0.225f};
    for (int y = 0; y < bgr.rows; ++y) {
        const auto* row = bgr.ptr<cv::Vec3b>(y);
        for (int x = 0; x < bgr.cols; ++x) {
            for (int c = 0; c < 3; ++c) {
                const float v = row[x][c] / 255.f;
                input[c * plane + y * width + x] = detect ? (v - mean[c]) / sd[c] : 2.f * v - 1.f;
            }
        }
    }
    const auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const std::array<int64_t, 4> shape{1, 3, bgr.rows, width};
    auto tensor =
        Ort::Value::CreateTensor<float>(mem, input.data(), input.size(), shape.data(), shape.size());
    const char* names[] = {"x", "fetch_name_0"};
    auto out = session.Run(Ort::RunOptions{nullptr}, names, &tensor, 1, names + 1, 1);
    return std::move(out.front());
}

std::vector<Line> detectLines(Ort::Session& det, const cv::Mat& image) {
    const auto align = [](int n) { return std::max(32, ((n + 16) / 32) * 32); };
    cv::Mat scaled;
    cv::resize(image, scaled, {align(image.cols), align(image.rows)});
    auto out = infer(det, scaled, true, scaled.cols);
    const auto info = out.GetTensorTypeAndShapeInfo();
    const auto shape = info.GetShape();
    if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || shape.size() != 4 || shape[0] != 1 ||
        shape[1] != 1 || shape[2] <= 0 || shape[3] <= 0)
        throw std::runtime_error("bad det shape");
    cv::Mat map(int(shape[2]), int(shape[3]), CV_32F, out.GetTensorMutableData<float>());
    if (!cv::checkRange(map, true, nullptr, 0, 1.0001)) throw std::runtime_error("bad DB map");
    const float sx = float(image.cols) / map.cols, sy = float(image.rows) / map.rows;
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(map > 0.2f, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    std::vector<Line> result;
    for (const auto& points : contours) {
        auto r = cv::boundingRect(points);
        if (r.height < 3 || r.width < 5) continue;
        const double score = cv::mean(map(r))[0];
        // Small's horizontal DB boxes are shrunken. Expand a rectangle by
        // area * unclip_ratio / perimeter. A little extra padding (1.75 vs
        // the reference 1.4) leaves more context for small kana and shadows.
        const float pad = 1.75f * r.width * r.height / (2.f * (r.width + r.height));
        QRect box(QPoint(qRound((r.x - pad) * sx), qRound((r.y - pad) * sy)),
                  QPoint(qRound((r.br().x + pad) * sx) - 1, qRound((r.br().y + pad) * sy) - 1));
        box &= QRect(0, 0, image.cols, image.rows);
        const bool touchesEdge = r.x == 0 || r.y == 0 || r.br().x == map.cols || r.br().y == map.rows;
        result.push_back({box, float(score), {}, touchesEdge});
    }
    std::sort(result.begin(), result.end(),
              [](const Line& a, const Line& b) { return a.box.center().y() < b.box.center().y(); });
    // Dialogue often has an ideographic space after a question or exclamation.
    // DB may return two islands. Crop across the gap once, preserving spacing.
    std::vector<Line> rows;
    for (const auto& part : result) {
        if (!rows.empty()) {
            auto& back = rows.back();
            const auto& a = back.box;
            const auto& b = part.box;
            const int height = std::min(a.height(), b.height());
            const int gap = std::max(a.left(), b.left()) - std::min(a.right(), b.right());
            if (std::abs(a.center().y() - b.center().y()) < height / 3 && gap < 3 * height) {
                back.box |= b;
                back.clipped |= part.clipped;
                back.detection = std::min(back.detection, part.detection);
                continue;
            }
        }
        rows.push_back(part);
    }
    return rows;
}
}

struct SmallOcr::Impl {
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "myasr-ocr"};
    Ort::Session det{nullptr}, rec{nullptr};
    QStringList alphabet;

    explicit Impl(const QString& root) : alphabet(loadAlphabet(root)) {
        verifyFile(root + "/det/inference.yml", 885,
                   "193f435274bf9f0b5f71a929bbfbcf148282df7e633b34e7c373e8f44741b516");
        const auto a = verifyFile(root + "/det/inference.onnx", 9880512,
                                  "d73e0058b7a8086bbd57f3d10b8bcd4ff95363f67e06e2762b5e814fe9c9410e");
        const auto b = verifyFile(root + "/rec/inference.onnx", 21159378,
                                  "5435fd747c9e0efe15a96d0b378d5bd157e9492ed8fd80edf08f30d02fa24634");
        auto opts = options();
        det = Ort::Session(env, a.data(), a.size(), opts);
        rec = Ort::Session(env, b.data(), b.size(), opts);
    }
};

SmallOcr::SmallOcr(const QString& root) {
    // GetApi returns null on an older runtime. The C++ wrapper otherwise
    // dereferences it inside the very first Ort::Env constructor.
    static const bool compatible=[] {
        const auto* api=OrtGetApiBase()->GetApi(ORT_API_VERSION);
        if (!api) return false;
        Ort::InitApi(api);
        return true;
    }();
    if (!compatible) throw std::runtime_error("incompatible ONNX Runtime");
    impl_=std::make_unique<Impl>(root);
}
SmallOcr::~SmallOcr() = default;

std::vector<Line> SmallOcr::read(const QImage& region) {
    if (region.isNull() || region.width() > 4096 || region.height() > 2048)
        throw std::runtime_error("invalid ROI");
    auto pixels = region.convertToFormat(QImage::Format_BGR888);
    cv::Mat bgr(pixels.height(), pixels.width(), CV_8UC3, pixels.bits(), pixels.bytesPerLine());
    auto lines = detectLines(impl_->det, bgr);
    for (auto& line : lines) {
        const auto b = line.box;
        const int width = qCeil(48. * b.width() / b.height());
        if (width > 3200) continue;
        cv::Mat resized;
        cv::resize(bgr(cv::Rect(b.x(), b.y(), b.width(), b.height())), resized, {width, 48});
        auto output = infer(impl_->rec, resized, false, std::max(320, width));
        const auto info = output.GetTensorTypeAndShapeInfo();
        const auto shape = info.GetShape();
        if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || shape.size() != 3 ||
            shape[0] != 1 || shape[1] < 1 || shape[2] != impl_->alphabet.size())
            throw std::runtime_error("bad rec shape");
        line.value = decodeCtc({output.GetTensorData<float>(), info.GetElementCount()}, int(shape[2]),
                               impl_->alphabet);
    }
    return lines;
}

}
