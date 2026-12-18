#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <vector>

namespace myasr::ocr {
// Interface private to this build. Neither OpenCV nor ORT is imported by the
// executable, so a damaged installation can still start in voice mode.
struct Row {
    QRect ink;
    QString text;
};
struct Page {
    QImage patch; // physical ROI pixels, alpha zero outside the current strokes
    std::vector<Row> rows;
    QColor inkColor;
};

class Engine {
public:
    virtual ~Engine() = default;
    virtual Page recognize(const QImage& image) = 0;
    virtual QImage repaint(const QImage& image, const QImage& previousPatch) = 0;
};
using CreateEngine = Engine* (*)() noexcept;
}
