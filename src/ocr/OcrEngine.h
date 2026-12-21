#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <QStringList>
#include <vector>

namespace myasr::ocr {
// Interface private to this build. Neither OpenCV nor ORT is imported by the
// executable, so a damaged installation can still start in voice mode.
struct Row {
    QRect ink;
    QString text;
};
struct PageDiagnostics {
    QString reason;
    int detectedLines{};
    int keptLines{};
    int skippedLines{};
    QStringList skipReasons;
    float minDetection{};
    float minRecognition{};
    int elapsedMs{};
    bool paddedFallback{};
};
struct Page {
    QImage patch; // physical ROI pixels, alpha zero outside the current strokes
    std::vector<Row> rows;
    QColor inkColor;
    PageDiagnostics diagnostics;
};

class Engine {
public:
    virtual ~Engine() = default;
    virtual Page recognize(const QImage& image, bool paddedFallback = false) = 0;
    virtual QImage repaint(const QImage& image, const QImage& previousPatch) = 0;
};
using CreateEngine = Engine* (*)() noexcept;
inline constexpr char createEngineSymbol[] = "myasrCreateOcrV2";
}
