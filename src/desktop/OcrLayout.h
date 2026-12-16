#pragma once

#include "core/HistoryStore.h"
#include "ocr/OcrEngine.h"
#include <QFont>
#include <QTextLayout>
#include <memory>

namespace myasr::desktop {
enum class OcrUpdate { Dialogue, Refresh, Repaint };

struct OcrStyle {
    QStringList families{"Yu Gothic UI","Meiryo"};
    double points{20};
    QColor ink{"#fff4ec"};
    int fontWeight{600};
    double letterSpacing{0};
    double outlineWidth{0};
    QColor outlineColor;  // Invalid keeps automatic contrast.
    bool shadow{true};
    bool lookupUnderline{true};
    bool operator==(const OcrStyle&) const = default;
};

class OcrLayout {
public:
    // The retained QTextLines use the same origin, font and scale as the paths.
    // Everything in this class is in physical ROI pixels.
    bool render(const ocr::Page&, const OcrStyle&, double dpr,
                const std::vector<core::Annotation>& annotations,
                OcrUpdate update = OcrUpdate::Dialogue);
    bool replacePatch(const QImage& patch);
    void resetCalibration();
    std::pair<int,int> hit(QPointF pixel) const;
    const QImage& image() const { return image_; }
    double sizePx() const { return px_; }
    double lockedPx() const { return lockedPx_; }
    double estimatePx() const { return estimatePx_; }
private:
    struct CalibrationKey {
        QStringList families;
        double points;
        int weight;
        double spacing, outline;
        bool shadow;
        double dpr;
        QSize region;
        bool operator==(const CalibrationKey&) const = default;
    };
    CalibrationKey key_{};
    double lockedPx_{}, pendingPx_{}, estimatePx_{};
    struct Target {
        std::unique_ptr<QTextLayout> layout;
        QRectF bounds;
        double left;
    };
    std::vector<Target> targets_;
    QImage foreground_, image_;
    double px_{};
};
}
