#pragma once
#include "ocr/OcrEngine.h"
#include "ocr/SmallOcr.h"
#include <opencv2/core.hpp>
#include <span>
#include <stdexcept>

namespace myasr::ocr {
struct Unusable : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct Visual {
    QColor color;
    cv::Mat erase;
    std::vector<Row> rows;
    std::vector<LineSkip> skipped;
    QString reason;
};
bool hasLetterOrNumber(const QString& text);
Visual analyze(const QImage& image, const std::vector<Line>& lines);
Visual analyzeLines(const QImage& image, const std::vector<Line>& lines,
                    std::span<const LineSkip> priorSkipped = {});
QImage clean(const QImage& original, const cv::Mat& mask);
}
