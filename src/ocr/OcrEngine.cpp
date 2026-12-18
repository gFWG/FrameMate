#include "ocr/Restoration.h"

#include <QCoreApplication>
#include <QPainter>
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
    Page recognize(const QImage& image) override {
        const auto lines=reader.read(image);
        if (!rejection(lines,image.size()).isEmpty()) return {};
        try {
            auto visual=analyze(image,lines);
            return {makePatch(image,visual.erase),std::move(visual.rows),visual.color};
        } catch (const Unusable&) {
            return {};
        }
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

extern "C" __declspec(dllexport) Engine* myasrCreateOcr() noexcept {
    try { return new SmallEngine; }
    catch (...) { return nullptr; }
}

extern "C" __declspec(dllexport) bool myasrOcrSelfTest() noexcept {
    try {
        std::unique_ptr<Engine> engine(myasrCreateOcr());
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
