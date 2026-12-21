#include "ocr/Restoration.h"

#include <QColor>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

using namespace myasr::ocr;

namespace {
void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

QFont dialogueFont(int pixelSize = 32) {
    QFont font(QStringLiteral("Yu Gothic UI"));
    font.setPixelSize(pixelSize);
    font.setBold(true);
    return font;
}

double missedStrokeRatio(const QImage& referenceMask, const cv::Mat& erase) {
    int total = 0;
    int missed = 0;
    for (int y = 0; y < referenceMask.height(); ++y) {
        const auto* refRow = reinterpret_cast<const QRgb*>(referenceMask.constScanLine(y));
        const auto* eraseRow = erase.ptr<uchar>(y);
        for (int x = 0; x < referenceMask.width(); ++x) {
            if (qAlpha(refRow[x]) < 128) continue;
            ++total;
            if (eraseRow[x] == 0) ++missed;
        }
    }
    check(total > 50, "reference stroke mask must contain visible strokes");
    return double(missed) / double(total);
}

void fadeInErasure() {
    QImage image(720, 140, QImage::Format_RGB32);
    image.fill(QColor(0xF0, 0xF0, 0xF0));

    const QFont font = dialogueFont(32);
    const QColor ink(0x6E, 0x6E, 0x6E);

    QPainter painter(&image);
    painter.setFont(font);
    painter.setPen(ink);
    painter.drawText(30, 74, QString::fromUtf8("今日はいい天気"));

    struct Segment {
        int x;
        double alpha;
        QString text;
        QImage ref;
    };
    std::vector<Segment> segments = {
        {270, 0.40, QString::fromUtf8("です"), {}},
        {360, 0.60, QString::fromUtf8("ね、"), {}},
        {450, 0.80, QString::fromUtf8("明日"), {}},
        {540, 1.00, QString::fromUtf8("晴れ"), {}},
    };
    for (auto& seg : segments) {
        painter.setPen(QColor(ink.red(), ink.green(), ink.blue(), qRound(seg.alpha * 255.0)));
        painter.drawText(seg.x, 74, seg.text);

        seg.ref = QImage(image.size(), QImage::Format_ARGB32);
        seg.ref.fill(Qt::transparent);
        QPainter refPainter(&seg.ref);
        refPainter.setFont(font);
        refPainter.setPen(ink);
        refPainter.drawText(seg.x, 74, seg.text);
    }
    painter.end();

    const Line line{
        QRect(24, 32, 660, 56),
        0.95f,
        {QString::fromUtf8("今日はいい天気ですね、明日晴れ"), 0.95f},
        false
    };
    const Visual visual = analyze(image, {line});
    check(std::abs(visual.color.red() - ink.red()) <= 8 &&
              std::abs(visual.color.green() - ink.green()) <= 8 &&
              std::abs(visual.color.blue() - ink.blue()) <= 8,
          "foreground ink color must match fully visible strokes");

    for (const auto& seg : segments) {
        const double missed = missedStrokeRatio(seg.ref, visual.erase);
        if (missed >= 0.05) {
            std::cerr << "faded segment alpha=" << seg.alpha << " missed=" << missed << '\n';
            std::exit(1);
        }
    }
}

void colorfulPortraitNotOverErased() {
    QImage image(720, 160, QImage::Format_RGB32);
    QPainter painter(&image);
    const std::vector<QColor> stripes = {
        QColor(220, 90, 95),
        QColor(85, 130, 225),
        QColor(95, 195, 115),
        QColor(235, 175, 125),
        QColor(165, 95, 205),
    };
    for (int x = 0; x < image.width(); x += 24) {
        painter.fillRect(x, 0, 24, image.height(), stripes[size_t((x / 24) % int(stripes.size()))]);
    }
    // Translucent light dialogue box over colorful portrait stripes.
    painter.fillRect(QRect(12, 20, 696, 120), QColor(245, 245, 245, 150));

    const QFont font = dialogueFont(32);
    const QColor ink(0x4C, 0x4C, 0x4C);
    const QString text = QString::fromUtf8("背景に色があっても大丈夫");
    painter.setFont(font);
    painter.setPen(ink);
    painter.drawText(30, 82, text);
    painter.end();

    QImage textRef(image.size(), QImage::Format_ARGB32);
    textRef.fill(Qt::transparent);
    {
        QPainter refPainter(&textRef);
        refPainter.setFont(font);
        refPainter.setPen(ink);
        refPainter.drawText(30, 82, text);
    }

    const Line line{
        QRect(24, 38, 650, 60),
        0.95f,
        {text, 0.95f},
        false
    };
    const Visual visual = analyze(image, {line});
    check(missedStrokeRatio(textRef, visual.erase) < 0.05,
          "text strokes over colorful translucent box must still be erased");

    // Verify exposed colorful stripes inside line.box (right of text) are not over-erased.
    int exposedTotal = 0;
    int exposedErased = 0;
    for (int y = 40; y < 96; ++y) {
        const auto* eraseRow = visual.erase.ptr<uchar>(y);
        for (int x = 470; x < 670; ++x) {
            ++exposedTotal;
            if (eraseRow[x] != 0) ++exposedErased;
        }
    }
    const double overErase = double(exposedErased) / double(exposedTotal);
    if (overErase >= 0.02) {
        std::cerr << "over-erased colorful portrait ratio=" << overErase << '\n';
        std::exit(1);
    }
}

QImage grayscaleTexture() {
    QImage image(200, 80, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const int shade = 212 + (3 * x + 5 * y) % 19;
            image.setPixel(x, y, qRgb(shade, shade, shade));
        }
    }
    return image;
}

void grayscaleTextureCleanup() {
    auto background = grayscaleTexture();
    // These contrast specks can enter the faded-stroke mask on either side of the text.
    background.setPixel(2, 30, qRgb(160, 160, 160));
    background.setPixel(178, 30, qRgb(160, 160, 160));
    auto image = background;
    const QRect strokes[] = {{32, 24, 4, 12}, {46, 24, 4, 12}, {60, 24, 4, 12}};
    {
        QPainter painter(&image);
        for (const auto& stroke : strokes) painter.fillRect(stroke, QColor(60, 60, 60));
    }
    const Line line{QRect(0, 18, 190, 26), 0.95f, {QStringLiteral("川川川"), 0.95f}, false};
    const auto visual = analyze(image, {line});
    check(visual.rows.size() == 1 && visual.rows.front().ink == QRect(32, 24, 32, 12),
          "grayscale texture widened or shifted the full-strength ink bounds");
    check(visual.erase.at<uchar>(30, 2) != 0 && visual.erase.at<uchar>(30, 178) != 0,
          "texture fixture did not exercise mask pixels outside the ink bounds");

    const auto cleaned = clean(image, visual.erase);
    for (const auto& stroke : strokes) {
        for (int y = stroke.top(); y <= stroke.bottom(); ++y) {
            for (int x = stroke.left(); x <= stroke.right(); ++x) {
                check(std::abs(qGray(cleaned.pixel(x, y)) - qGray(background.pixel(x, y))) <= 16,
                      "inpaint left visible text on the grayscale texture");
            }
        }
    }
    int erasedTexture = 0;
    for (int y = line.box.top(); y <= line.box.bottom(); ++y) {
        for (int x = 72; x <= line.box.right(); ++x) {
            if (visual.erase.at<uchar>(y, x) != 0) {
                ++erasedTexture;
            } else {
                check(cleaned.pixel(x, y) == background.pixel(x, y),
                      "inpaint changed grayscale texture outside the erase mask");
            }
        }
    }
    check(erasedTexture < 25, "erase mask covered too much exposed grayscale texture");
}

void overlappingLinesPreserveMask() {
    auto image = grayscaleTexture();
    {
        QPainter painter(&image);
        const QColor ink(60, 60, 60);
        painter.fillRect(30, 20, 5, 8, ink);
        painter.fillRect(44, 20, 5, 8, ink);
        painter.fillRect(30, 40, 5, 8, ink);
        painter.fillRect(44, 40, 5, 8, ink);
        // The upper row detects this faded stroke just inside the lower OCR box.
        painter.fillRect(110, 28, 3, 1, QColor(150, 150, 150));
    }
    const Line upper{QRect(20, 15, 110, 23), 0.95f, {QStringLiteral("川川"), 0.95f}, false};
    const Line lower{QRect(20, 28, 110, 25), 0.95f, {QStringLiteral("川川"), 0.95f}, false};
    const auto upperOnly = analyze(image, {upper});
    const auto lowerOnly = analyze(image, {lower});
    check(upperOnly.erase.at<uchar>(28, 111) != 0 && lowerOnly.erase.at<uchar>(28, 111) == 0,
          "overlap fixture did not isolate an upper-row mask pixel inside the lower box");

    cv::Mat expected;
    cv::bitwise_or(upperOnly.erase, lowerOnly.erase, expected);
    const auto combined = analyze(image, {upper, lower});
    check(cv::norm(combined.erase, expected, cv::NORM_INF) == 0,
          "overlapping OCR boxes did not preserve the union of both row masks");
}

void rejectedRowPreservesOriginalInk() {
    auto image = grayscaleTexture();
    {
        QPainter painter(&image);
        const QColor ink(60, 60, 60);
        painter.fillRect(30, 20, 5, 8, ink);
        painter.fillRect(55, 20, 5, 8, ink);
        painter.fillRect(30, 30, 5, 6, ink);
        painter.fillRect(55, 30, 5, 6, ink);
    }
    const Line kept{QRect(20, 15, 55, 20), 0.95f, {QStringLiteral("川川"), 0.95f}, false};
    // A clipped detection overlaps the kept crop and extends outside the ROI.
    const std::vector<LineSkip> skipped{{QRect(-5, 29, 85, 13), "clipped", 0.95f, 0.95f},
                                        {QRect(-30, 5, 10, 15), "clipped", 0.95f, 0.95f}};
    const auto unprotected = analyzeLines(image, {kept});
    check(!unprotected.erase.empty() && unprotected.erase.at<uchar>(32, 31) != 0,
          "fixture must include rejected ink in the kept crop's core mask");
    const auto protectedRow = analyzeLines(image, {kept}, skipped);
    check(protectedRow.rows.size() == 1 && protectedRow.rows.front().ink.bottom() < 29 &&
              protectedRow.erase.at<uchar>(24, 31) != 0 &&
              cv::countNonZero(protectedRow.erase(cv::Rect(0, 29, 80, 13))) == 0,
          "rejected box must block both core erasure and neighboring dilation");
}

void lateRejectedRowPreservesOriginalInk() {
    auto image = grayscaleTexture();
    {
        QPainter painter(&image);
        const QColor ink(60, 60, 60);
        painter.fillRect(30, 20, 5, 8, ink);
        painter.fillRect(55, 20, 5, 8, ink);
        painter.fillRect(0, 30, 4, 8, ink);
        painter.fillRect(30, 30, 5, 8, ink);
    }
    const Line kept{QRect(20, 15, 55, 20), 0.95f, {QStringLiteral("川川"), 0.95f}, false};
    const Line edge{QRect(0, 29, 40, 13), 0.95f, {QStringLiteral("川"), 0.95f}, false};
    const auto unprotected = analyzeLines(image, {kept});
    check(unprotected.erase.at<uchar>(32, 31) != 0,
          "fixture must include edge-row ink in the retained row's core mask");
    const auto result = analyzeLines(image, {kept, edge});
    check(result.skipped.size() == 1 && result.skipped.front().reason == "ink_touches_edge",
          "overlapping row must be rejected during restoration");
    check(result.rows.size() == 1 && result.rows.front().ink.bottom() < edge.box.top() &&
              result.erase.at<uchar>(24, 31) != 0 &&
              cv::countNonZero(result.erase(cv::Rect(0, 29, 40, 13))) == 0,
          "late rejection must protect ink and update the retained row bounds");
}

void selectiveLines() {
    QImage image(300, 175, QImage::Format_RGB32);
    // Vary the background shade so foreground voting tests the strokes.
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const int shade = 30 + (3 * x + 5 * y) % 31;
            image.setPixel(x, y, qRgb(shade, shade, shade));
        }
    }
    QPainter painter(&image);
    for (int x = 24; x < 64; x += 8) {
        painter.fillRect(x, 22, 3, 14, Qt::white);
        // A whole line of unclaimed ink that used to trip the missing-line fuse.
        painter.fillRect(x, 135, 3, 14, Qt::white);
    }
    painter.fillRect(0, 58, 4, 14, Qt::white);
    painter.fillRect(12, 58, 4, 14, Qt::white);
    // Two ellipses followed by the closing bracket, detected on its own.
    for (int x = 105; x <= 145; x += 8) painter.fillRect(x, 111, 3, 3, Qt::white);
    painter.fillRect(169, 99, 3, 18, Qt::white);
    painter.fillRect(161, 114, 11, 3, Qt::white);
    painter.end();

    const Line valid{{20, 16, 80, 28}, .95f, {"川川", .95f}};
    const Line edge{{0, 53, 25, 26}, .95f, {"川", .95f}};
    const Line missing{{30, 78, 70, 20}, .95f, {"空", .95f}};
    const Line bracket{{158, 96, 20, 25}, .95f, {"」", .95f}};
    const auto result = analyzeLines(image, {valid, edge, missing, bracket});
    check(result.reason.isEmpty() && result.rows.size() == 1 && result.rows[0].text == valid.value.text &&
              result.color == Qt::white, "only the valid line should be rendered");
    check(result.skipped.size() == 3 && result.skipped[0].reason == "ink_touches_edge" &&
              result.skipped[1].reason == "line_without_ink" &&
              result.skipped[2].reason == "partial_punctuation", "restoration skip diagnostics");
    check(result.erase.at<uchar>(25, 24) != 0 &&
              cv::countNonZero(result.erase.rowRange(53, image.height())) == 0,
          "edge ink, unclaimed line and punctuation fragment must remain intact");

    const auto orphan = analyzeLines(image, {bracket});
    check(orphan.rows.empty() && orphan.reason == "no_valid_lines" &&
              orphan.skipped.size() == 1 && orphan.skipped[0].reason == "partial_punctuation",
          "zero surviving rows must preserve their skip reasons");
    QPainter(&image).fillRect(100, 106, 55, 14, QColor(30, 30, 30));
    check(analyze(image, {bracket}).rows.size() == 1, "isolated punctuation can be rendered");
    check(hasLetterOrNumber(QString::fromUcs4(U"𠮷")) && hasLetterOrNumber("１２") &&
              !hasLetterOrNumber("……」"), "classify Unicode scalars including supplementary ideographs");
    check(analyzeLines(image, {missing}).reason == "no_foreground", "report global foreground failure");
    try {
        analyze(image, {missing});
    } catch (const Unusable&) {
        return;
    }
    check(false, "analyze must reject a line with no consistent foreground");
}
}

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    fadeInErasure();
    colorfulPortraitNotOverErased();
    grayscaleTextureCleanup();
    overlappingLinesPreserveMask();
    rejectedRowPreservesOriginalInk();
    lateRejectedRowPreservesOriginalInk();
    selectiveLines();
    return 0;
}
