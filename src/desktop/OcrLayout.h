#pragma once

#include "core/HistoryStore.h"
#include "ocr/OcrEngine.h"
#include <QFont>
#include <QTextLayout>
#include <memory>

namespace myasr::desktop {
struct OcrStyle {
    QStringList families{"Yu Gothic UI","Meiryo"};
    double points{20};
    QColor ink{"#f7faf6"};
    int fontWeight{600};
    double letterSpacing{0};
    double outlineWidth{0};
    bool shadow{true};
    bool lookupUnderline{true};
    bool operator==(const OcrStyle&) const = default;
};

class OcrLayout {
public:
    // The retained QTextLines use the same origin, font and scale as the paths.
    // Everything in this class is in physical ROI pixels.
    bool render(const ocr::Page&, const OcrStyle&, double dpr,
                const std::vector<core::Annotation>& annotations);
    std::pair<int,int> hit(QPointF pixel) const;
    bool intersects(const QRectF& area) const;
    const QImage& image() const { return image_; }
    double sizePx() const { return px_; }
private:
    struct Target {
        std::unique_ptr<QTextLayout> layout;
        QRectF bounds;
        double left;
    };
    std::vector<Target> targets_;
    QImage image_;
    double px_{};
};
}
