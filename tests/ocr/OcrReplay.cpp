#include "ocr/SmallOcr.h"

#include <QGuiApplication>
#include <QPainter>
#include <opencv2/imgproc.hpp>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>

using namespace myasr::ocr;
int compare(const QString& input, const QString& output);
void checkLayout();

namespace {
void require(bool test, const char* message) {
    if (!test) throw std::runtime_error(message);
}

template <typename F> void mustReject(F f) {
    try {
        f();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("invalid model data was accepted");
}

void reference() {
    const auto model = QString::fromUtf8(MYASR_OCR_MODEL_DIR);
    const auto table = loadAlphabet(model);
    require(table.size() == 18710 && table.front().isEmpty() && table.back() == " ", "alphabet");
    const auto kana = table.indexOf(QStringLiteral("あ"));
    require(kana > 0, "missing kana");
    const int classes = int(table.size());
    std::vector<float> pred(7 * classes);
    int step = 0;
    for (int k : {int(kana), int(kana), 0, int(kana), classes - 1, 1, 0})
        pred[step++ * classes + k] = 0.91f;
    auto decoded = decodeCtc(pred, classes, table);
    require(decoded.text == QStringLiteral("ああ !") && std::abs(decoded.score - .91f) < .001f,
            "CTC collapse");
    mustReject([&] { decodeCtc(pred, classes - 1, table); });
    pred[1] = std::numeric_limits<float>::quiet_NaN();
    mustReject([&] { decodeCtc(pred, classes, table); });
    std::fill(pred.begin(), pred.end(), 0.f);
    require(decodeCtc(pred, classes, table).text.isEmpty(), "blank-only prediction");
    mustReject([&] { verifyFile(model + "/det/inference.yml", 885, QByteArray(64, '0')); });
    mustReject([&] { verifyFile(model + "/rec/inference.onnx", 42, {}); });
    SmallOcr engine(model);
    QImage sample(680, 178, QImage::Format_RGB32);
    sample.fill(QColor("#222541"));
    QPainter p(&sample);
    QFont font("Yu Gothic");
    font.setPixelSize(38);
    font.setBold(true);
    p.setFont(font);
    p.setPen(Qt::white);
    p.drawText(32, 66, QStringLiteral("今日はいい天気です"));
    p.drawText(32, 138, QStringLiteral("日本語の勉強"));
    p.end();
    auto lines = engine.read(sample);
    for (const auto& line : lines)
        std::cout << line.value.text.toStdString() << " det=" << line.detection << " rec=" << line.value.score
                  << '\n';
    require(lines.size() == 2 && lines[0].value.text == QStringLiteral("今日はいい天気です") &&
                lines[1].value.text == QStringLiteral("日本語の勉強"),
            "synthetic Japanese reference");
    require(filterLines(lines, sample.size()).kept.size() == 2, "clear sentence rejected");
    require(lines[0].box.contains(120, 45) && lines[1].box.contains(120, 117),
            "wrong reference line locations");
}

void filtering() {
    const QSize size(300, 160);
    const Line first{{20, 20, 80, 24}, 0.9f, {"first", 0.95f}};
    const Line last{{20, 120, 120, 26}, 0.8f, {"last", 0.95f}};
    const Line weak{{20, 50, 80, 24}, 0.7f, {"weak", 0.84f}};
    const Line clipped{{20, 78, 80, 24}, 0.8f, {"clipped", 0.95f}, true};
    const Line empty{{20, 94, 80, 24}, 0.8f, {"  ", 0.95f}};
    const Line nonfinite{{40, 44, 80, 24}, std::numeric_limits<float>::infinity(), {"invalid", 1.f}};
    const Line outside{{-2, 94, 80, 24}, 0.9f, {"outside", 1.f}};
    const Line overlap{{35, 23, 95, 24}, 0.88f, {"overlap", 0.96f}};
    const auto result = filterLines({last, clipped, overlap, weak, first, empty, nonfinite, outside}, size);
    require(result.kept.size() == 2 && result.kept[0].value.text == "first" &&
                result.kept[1].value.text == "last",
            "line filtering must preserve valid rows in reading order");
    require(result.skipped.size() == 6 && result.skipped[0].reason == "clipped" &&
                result.skipped[1].reason == "low_score" && result.skipped[2].reason == "empty_line" &&
                result.skipped[3].reason == "low_score" && result.skipped[4].reason == "clipped" &&
                result.skipped[5].reason == "overlap" && result.skipped[5].box == overlap.box,
            "per-line rejection reasons");
    require(filterLines({weak, clipped, empty, nonfinite}, size).kept.empty(), "all-invalid result");
    Line wider = first;
    wider.box.setWidth(100);
    require(filterLines({first, wider}, size).kept.front().box == wider.box, "confidence tie keeps wider line");
}

void detection() {
    const QSize size(180, 100);
    cv::Mat map = cv::Mat::zeros(size.height(), size.width(), CV_32F);
    const std::array<cv::Rect, 4> regions{{{14, 19, 15, 14}, {44, 15, 19, 14},
                                           {85, 22, 17, 14}, {120, 19, 12, 13}}};
    map(cv::Rect(14, 19, 3, 14)).setTo(.55f);
    map(cv::Rect(14, 30, 15, 3)).setTo(.55f);
    map(regions[1]).setTo(.92f);
    map(regions[2]).setTo(.72f);
    map(regions[3]).setTo(.44f);
    map(cv::Rect(12, 64, 25, 13)).setTo(.78f);
    require(cv::mean(map(regions[0]))[0] < .45, "contour fixture must fail a rectangular mean");
    const auto rows = detail::postProcessDb(map, size, 0);
    require(rows.size() == 2, "three islands must merge into one row with another row kept separately");
    QRect joined;
    double scoreSum = 0;
    double areaSum = 0;
    for (size_t i = 0; i < regions.size(); ++i) {
        cv::Mat single = cv::Mat::zeros(map.size(), map.type());
        map(regions[i]).copyTo(single(regions[i]));
        const auto part = detail::postProcessDb(single, size, 0);
        if (i == 3) {
            require(part.empty(), "weak DB contour must be rejected before merging");
            continue;
        }
        require(part.size() == 1, "each strong DB island must survive");
        if (i == 0) require(std::abs(part[0].detection - .55f) < .001f, "score must use contour mask");
        joined |= part[0].box;
        const double area = part[0].box.width() * part[0].box.height();
        scoreSum += part[0].detection * area;
        areaSum += area;
    }
    require(rows[0].box == joined && rows[0].box.center().y() < rows[1].box.center().y() &&
                std::abs(rows[0].detection - scoreSum / areaSum) < .001,
            "keep all strong islands with an area-weighted score in reading order");

    const QSize bridgeSize(460, 80);
    cv::Mat bridge = cv::Mat::zeros(bridgeSize.height(), bridgeSize.width(), CV_32F);
    bridge(cv::Rect(20, 19, 35, 13)).setTo(.9f);
    bridge(cv::Rect(320, 29, 35, 13)).setTo(.9f);
    bridge(cv::Rect(62, 39, 35, 13)).setTo(.9f);
    const auto separated = detail::postProcessDb(bridge, bridgeSize, 0);
    require(separated.size() == 3 && separated[0].box.contains(37, 25) &&
                separated[1].box.contains(337, 35) && separated[2].box.contains(79, 45),
            "distant middle island at y=35 must not bridge rows at y=25 and y=45");

    map.setTo(0);
    map(cv::Rect(0, 15, 20, 15)).setTo(.8f);
    require(detail::postProcessDb(map, size, 0).front().clipped, "unpadded core at the edge is clipped");
    cv::Mat padded = cv::Mat::zeros(map.rows + 32, map.cols + 32, map.type());
    padded(cv::Rect(16, 31, 20, 15)).setTo(.8f);
    padded(cv::Rect(19, 75, 20, 15)).setTo(.8f);
    const auto recovered = detail::postProcessDb(padded, size, 16);
    require(recovered.size() == 2 && recovered[0].box.left() == 0 && recovered[0].clipped &&
                recovered[1].box.left() == 0 && !recovered[1].clipped,
            "padded coordinates clamp to ROI with clipping based on the original core");

}
}

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    const auto args = app.arguments();
    try {
        if (args.size() == 2 && args[1] == "reference")
            reference();
        else if (args.size() == 2 && args[1] == "filtering")
            filtering();
        else if (args.size() == 2 && args[1] == "db")
            detection();
        else if (args.size() == 2 && args[1] == "fit")
            checkLayout();
        else if (args.size() == 4 && args[1] == "compare")
            return compare(args[2], args[3]);
        else
            return 2;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
    return 0;
}
