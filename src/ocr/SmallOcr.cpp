#include "ocr/SmallOcr.h"

#include <QCryptographicHash>
#include <QFile>
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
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

namespace {
constexpr float boxThreshold = 0.45f;

bool topToBottom(const Line& a, const Line& b) {
    return a.box.center().y() < b.box.center().y();
}
}

FilterResult filterLines(const std::vector<Line>& lines, QSize region) {
    FilterResult result;
    const QRect bounds(QPoint(), region);
    std::vector<Line> candidates;
    const auto skip = [&](const Line& line, const QString& reason) {
        result.skipped.push_back({line.box, reason, line.detection, line.value.score});
    };
    for (const auto& line : lines) {
        if (line.clipped || !line.box.isValid() || !bounds.contains(line.box))
            skip(line, "clipped");
        else if (line.value.text.trimmed().isEmpty())
            skip(line, "empty_line");
        else if (!std::isfinite(line.detection) || !std::isfinite(line.value.score) ||
                 line.detection < boxThreshold || line.value.score < 0.85f)
            skip(line, "low_score");
        else
            candidates.push_back(line);
    }

    std::stable_sort(candidates.begin(), candidates.end(), [](const Line& a, const Line& b) {
        const auto aScore = a.value.score * a.detection;
        const auto bScore = b.value.score * b.detection;
        if (aScore != bScore) return aScore > bScore;
        return a.box.width() > b.box.width();
    });
    for (auto& line : candidates) {
        const bool overlaps = std::any_of(result.kept.begin(), result.kept.end(), [&](const Line& kept) {
            return 2 * std::abs(line.box.center().y() - kept.box.center().y()) <
                   std::min(line.box.height(), kept.box.height());
        });
        if (overlaps) skip(line, "overlap");
        else result.kept.push_back(std::move(line));
    }
    std::stable_sort(result.kept.begin(), result.kept.end(), topToBottom);
    return result;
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

std::vector<Line> detectLines(Ort::Session& det, const cv::Mat& image, int padPx) {
    const auto align = [](int n) { return std::max(32, ((n + 16) / 32) * 32); };
    cv::Mat work = image;
    if (padPx > 0)
        cv::copyMakeBorder(image, work, padPx, padPx, padPx, padPx, cv::BORDER_REPLICATE);
    cv::Mat scaled;
    cv::resize(work, scaled, {align(work.cols), align(work.rows)});
    auto out = infer(det, scaled, true, scaled.cols);
    const auto info = out.GetTensorTypeAndShapeInfo();
    const auto shape = info.GetShape();
    if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || shape.size() != 4 || shape[0] != 1 ||
        shape[1] != 1 || shape[2] <= 0 || shape[3] <= 0)
        throw std::runtime_error("bad det shape");
    const cv::Mat map(int(shape[2]), int(shape[3]), CV_32F, out.GetTensorMutableData<float>());
    if (!cv::checkRange(map, true, nullptr, 0, 1.0001)) throw std::runtime_error("bad DB map");
    return detail::postProcessDb(map, {image.cols, image.rows}, padPx);
}

bool sameRow(const QRect& a, const QRect& b) {
    const int overlap = std::min(a.bottom(), b.bottom()) - std::max(a.top(), b.top()) + 1;
    return 2 * overlap > std::min(a.height(), b.height()) ||
           2 * std::abs(a.center().y() - b.center().y()) < std::max(a.height(), b.height());
}
}

std::vector<Line> detail::postProcessDb(const cv::Mat& map, QSize region, int padPx) {
    const double sx = double(region.width() + 2 * padPx) / map.cols;
    const double sy = double(region.height() + 2 * padPx) / map.rows;
    const QRect bounds(QPoint(), region);
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(map > 0.2f, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    std::vector<Line> parts;
    for (const auto& points : contours) {
        const auto r = cv::boundingRect(points);
        if (r.height < 3 || r.width < 5) continue;
        const std::vector<std::vector<cv::Point>> polygon{points};
        cv::Mat mask = cv::Mat::zeros(r.size(), CV_8U);
        cv::fillPoly(mask, polygon, cv::Scalar(255), cv::LINE_8, 0, -r.tl());
        const float score = float(cv::mean(map(r), mask)[0]);
        if (score < boxThreshold) continue;

        // Expand the shrunken DB core to leave context for small kana and shadows.
        const double pad = 1.75 * r.area() / (2. * (r.width + r.height));
        QRect box(QPoint(qRound((r.x - pad) * sx) - padPx, qRound((r.y - pad) * sy) - padPx),
                  QPoint(qRound((r.br().x + pad) * sx) - padPx - 1,
                         qRound((r.br().y + pad) * sy) - padPx - 1));
        box &= bounds;
        if (!box.isValid()) continue;
        const bool touchesEdge = padPx == 0
            ? r.x == 0 || r.y == 0 || r.br().x == map.cols || r.br().y == map.rows
            : r.x * sx - padPx <= 0 || r.y * sy - padPx <= 0 ||
              (r.br().x - 1) * sx - padPx >= region.width() - 1 ||
              (r.br().y - 1) * sy - padPx >= region.height() - 1;
        parts.push_back({box, score, {}, touchesEdge});
    }

    std::stable_sort(parts.begin(), parts.end(), topToBottom);
    struct RowGroup {
        std::vector<Line> parts;
        QRect span;
        double meanY;
        double meanHeight;
    };
    std::vector<RowGroup> groups;
    for (const auto& part : parts) {
        const int center = part.box.center().y();
        RowGroup* best = nullptr;
        double bestDistance = std::numeric_limits<double>::infinity();
        for (auto& group : groups) {
            const int height = qRound(group.meanHeight);
            const int bandTop = qRound(group.meanY) - (height - 1) / 2;
            const QRect band(group.span.x(), bandTop, group.span.width(), height);
            // Keep the first island as a vertical anchor so a chain of
            // progressively lower islands cannot move the row into the next one.
            if (!sameRow(part.box, band) || !sameRow(part.box, group.parts.front().box)) continue;
            const int gap = std::max(part.box.left() - group.span.right(), group.span.left() - part.box.right()) - 1;
            const double distance = std::abs(center - group.meanY);
            if (gap >= 4 * std::max(height, part.box.height()) &&
                distance >= std::min(height, part.box.height()) / 4.0) continue;
            if (distance < bestDistance) {
                bestDistance = distance;
                best = &group;
            }
        }
        if (!best) {
            groups.push_back({{part}, part.box, double(center), double(part.box.height())});
        } else {
            best->parts.push_back(part);
            best->span |= part.box;
            const auto count = double(best->parts.size());
            best->meanY += (center - best->meanY) / count;
            best->meanHeight += (part.box.height() - best->meanHeight) / count;
        }
    }

    std::vector<Line> rows;
    for (auto& row : groups) {
        auto& group = row.parts;
        std::stable_sort(group.begin(), group.end(), [](const Line& a, const Line& b) {
            return a.box.left() < b.box.left();
        });
        auto current = group.front();
        double area = double(current.box.width()) * current.box.height();
        double weighted = current.detection * area;
        int maxHeight = current.box.height();
        for (size_t i = 1; i < group.size(); ++i) {
            const auto& part = group[i];
            const double partArea = double(part.box.width()) * part.box.height();
            const int gap = part.box.left() - current.box.right() - 1;
            if (gap >= 4 * std::max(maxHeight, part.box.height())) {
                current.detection = float(weighted / area);
                rows.push_back(current);
                current = part;
                area = partArea;
                weighted = part.detection * partArea;
                maxHeight = part.box.height();
            } else {
                current.box |= part.box;
                current.clipped |= part.clipped;
                area += partArea;
                weighted += part.detection * partArea;
                maxHeight = std::max(maxHeight, part.box.height());
            }
        }
        current.detection = float(weighted / area);
        rows.push_back(current);
    }
    std::stable_sort(rows.begin(), rows.end(), topToBottom);
    return rows;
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

std::vector<Line> SmallOcr::read(const QImage& region, int padPx) {
    if (region.isNull() || region.width() > 4096 || region.height() > 2048)
        throw std::runtime_error("invalid ROI");
    auto pixels = region.convertToFormat(QImage::Format_BGR888);
    cv::Mat bgr(pixels.height(), pixels.width(), CV_8UC3, pixels.bits(), pixels.bytesPerLine());
    auto lines = detectLines(impl_->det, bgr, padPx);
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
