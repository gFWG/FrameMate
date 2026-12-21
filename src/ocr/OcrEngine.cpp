#include "ocr/Restoration.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <memory>

namespace myasr::ocr {
namespace {
QImage makePatch(const QImage& image, const cv::Mat& mask) {
    auto output=clean(image,mask).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y=0; y<image.height(); ++y) {
        auto* dst=reinterpret_cast<QRgb*>(output.scanLine(y));
        const auto* alpha=mask.ptr<uchar>(y);
        for (int x=0; x<image.width(); ++x)
            if (!alpha[x]) dst[x]=0;
    }
    return output;
}

class SmallEngine final : public Engine {
    SmallOcr reader{QCoreApplication::applicationDirPath()+"/resources/ocr"};
public:
    Page recognize(const QImage& image, bool paddedFallback) override {
        QElapsedTimer timer;
        timer.start();
        Page page;
        auto& diagnostics = page.diagnostics;
        diagnostics.paddedFallback = paddedFallback;
        const auto collect = [&](const std::vector<LineSkip>& skipped) {
            for (const auto& line : skipped)
                if (!diagnostics.skipReasons.contains(line.reason)) diagnostics.skipReasons.append(line.reason);
        };

        try {
            const auto lines = reader.read(image, paddedFallback ? 16 : 0);
            diagnostics.detectedLines = int(lines.size());
            if (lines.empty()) {
                diagnostics.reason = "empty";
            } else {
                const auto score = [](float value) { return std::isfinite(value) ? value : 0.f; };
                diagnostics.minDetection = score(lines.front().detection);
                diagnostics.minRecognition = score(lines.front().value.score);
                for (const auto& line : lines) {
                    diagnostics.minDetection = std::min(diagnostics.minDetection, score(line.detection));
                    diagnostics.minRecognition = std::min(diagnostics.minRecognition, score(line.value.score));
                }
                const auto filtered = filterLines(lines, image.size());
                collect(filtered.skipped);
                auto visual = analyzeLines(image, filtered.kept, filtered.skipped);
                collect(visual.skipped);
                if (visual.rows.empty()) {
                    diagnostics.reason = visual.reason;
                } else {
                    page.patch = makePatch(image, visual.erase);
                    page.rows = std::move(visual.rows);
                    page.inkColor = visual.color;
                    diagnostics.reason = diagnostics.detectedLines == int(page.rows.size()) ? "ok" : "partial_kept";
                }
            }
        } catch (...) {
            diagnostics.reason = "recognition_failed";
        }
        diagnostics.keptLines = int(page.rows.size());
        diagnostics.skippedLines = diagnostics.detectedLines - diagnostics.keptLines;
        diagnostics.elapsedMs = int(timer.elapsed());
        return page;
    }
    QImage repaint(const QImage& image, const QImage& previous) override {
        if (image.size()!=previous.size() || previous.format()!=QImage::Format_ARGB32_Premultiplied)
            return {};
        cv::Mat mask(image.height(),image.width(),CV_8U);
        for (int y=0; y<image.height(); ++y) {
            const auto* src=reinterpret_cast<const QRgb*>(previous.constScanLine(y));
            auto* alpha=mask.ptr<uchar>(y);
            for (int x=0; x<image.width(); ++x) alpha[x]=uchar(qAlpha(src[x]));
        }
        return makePatch(image,mask);
    }
};
}

extern "C" __declspec(dllexport) Engine* myasrCreateOcrV2() noexcept {
    try { return new SmallEngine; }
    catch (...) { return nullptr; }
}

extern "C" __declspec(dllexport) bool myasrOcrSelfTest() noexcept {
    try {
        std::unique_ptr<Engine> engine(myasrCreateOcrV2());
        if (!engine) return false;
        QImage sample(680,178,QImage::Format_RGB32);
        sample.fill(QColor("#222541"));
        QPainter p(&sample);
        QFont font("Yu Gothic");
        font.setPixelSize(38);
        font.setBold(true);
        p.setFont(font);
        p.setPen(Qt::white);
        p.drawText(32,66,"今日はいい天気です");
        p.drawText(32,138,"日本語の勉強");
        p.end();
        const auto page=engine->recognize(sample);
        return page.rows.size()==2 && page.rows[0].text=="今日はいい天気です" &&
               page.rows[1].text=="日本語の勉強" && page.patch.size()==sample.size() &&
               page.patch.pixel(0,0)==0;
    } catch (...) { return false; }
}
}
