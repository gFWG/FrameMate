#include "desktop/OcrLayout.h"

#include <QGuiApplication>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

using myasr::desktop::OcrLayout;
using myasr::desktop::OcrStyle;
using myasr::desktop::OcrUpdate;
using myasr::ocr::Page;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool close(double a, double b, double tolerance = 0.01) {
    return std::abs(a - b) <= tolerance;
}

const QString text = QStringLiteral("日本語の文章です");

Page page(std::initializer_list<std::pair<int, int>> rows, QString content = text,
          QSize size = {1600, 500}) {
    Page result;
    result.patch = QImage(size, QImage::Format_ARGB32_Premultiplied);
    result.patch.fill(Qt::transparent);
    for (const auto [center, height] : rows)
        result.rows.push_back({QRect(40, center - height / 2, 300, height), content});
    return result;
}

double expectedEstimate(const OcrStyle& style, const QString& content, int height) {
    QFont font(style.families);
    font.setPixelSize(100);
    font.setWeight(static_cast<QFont::Weight>(style.fontWeight));
    font.setHintingPreference(QFont::PreferNoHinting);
    QPainterPath path;
    path.addText(0, 0, font, content);
    return 100.0 * height / path.boundingRect().height();
}

bool render(OcrLayout& layout, const Page& input, const OcrStyle& style,
            OcrUpdate update = OcrUpdate::Dialogue, double dpr = 1) {
    return layout.render(input, style, dpr, {}, update);
}

void initialAndMedian() {
    OcrStyle style;
    style.points = 72;
    style.shadow = false;
    OcrLayout layout;
    auto input = page({{90, 16}, {210, 20}, {330, 24}});
    require(render(layout, input, style), "valid three-line page did not render");
    const double expected = expectedEstimate(style, text, 20);
    require(close(layout.estimatePx(), expected, 0.1), "estimate is not the median of ink-height ratios");
    require(close(layout.lockedPx(), expected, 0.1), "first fitted estimate was not locked");
    require(close(layout.sizePx(), layout.lockedPx()), "first rendered size differs from lock");

    layout.resetCalibration();
    input = page({{90, 20}, {210, 50}});
    input.rows[1].text = QStringLiteral("！！？");
    require(render(layout, input, style), "valid line with punctuation did not render");
    require(close(layout.lockedPx(), expected, 0.1), "punctuation contaminated estimate");

    layout.resetCalibration();
    input.rows[1].text = QStringLiteral("猫");
    require(render(layout, input, style), "valid line with short line did not render");
    require(close(layout.lockedPx(), expected, 0.1), "short line contaminated estimate");

    layout.resetCalibration();
    require(!render(layout, page({{100, 25}}, QStringLiteral("！？")), style),
            "punctuation-only page calibrated");
    require(layout.lockedPx() == 0 && layout.image().isNull(), "invalid sample left a lock or image");
    require(!render(layout, page({{100, 25}}, QStringLiteral("猫")), style),
            "single-character page calibrated");
    require(layout.lockedPx() == 0, "short sample left a lock");

    style.points = 12;
    require(render(layout, page({{100, 40}}), style), "capped initial estimate did not render");
    require(close(layout.lockedPx(), 16.0, 0.1), "user point size was not applied as the cap");
}

void stableAndOverflow() {
    OcrStyle style;
    style.points = 72;
    style.shadow = false;
    OcrLayout layout;
    const auto one = page({{90, 20}});
    require(render(layout, one, style), "initial page did not render");
    const double locked = layout.lockedPx();
    for (const auto& input : {page({{90, 20}, {190, 20}}),
                              page({{90, 20}, {190, 20}, {290, 20}}),
                              page({{90, 20}}, QStringLiteral("日本語")),
                              page({{90, 20}}, text + text + text)}) {
        require(render(layout, input, style), "a fitting dialogue did not render");
        require(close(layout.sizePx(), locked), "line count or text length changed the locked size");
    }
    const auto oversized = page({{90, 20}}, QString(200, QChar(0x65e5)));
    require(!render(layout, oversized, style), "overflowing text was drawn");
    require(layout.image().isNull() && close(layout.lockedPx(), locked), "overflow changed the lock or left an image");
    require(layout.hit({45, 90}).first < 0, "overflow retained a hit target");
    require(!render(layout, page({{90, 20}, {94, 20}}), style), "overlapping lines were drawn");
    require(layout.image().isNull() && close(layout.lockedPx(), locked), "overlap damaged the lock");
    require(render(layout, one, style), "previous lock did not recover after failed layouts");
}

void correctionAndRefresh() {
    OcrStyle style;
    style.points = 72;
    style.shadow = false;
    const auto small = page({{100, 18}});
    const auto larger = page({{100, 30}});
    const auto nearLarger = page({{100, 31}});
    OcrLayout layout;
    require(render(layout, small, style), "small initial page did not render");
    const double original = layout.lockedPx();
    require(render(layout, larger, style) && close(layout.lockedPx(), original),
            "single larger sample changed the lock");
    require(render(layout, small, style) && close(layout.lockedPx(), original),
            "small sample changed the lock");
    require(render(layout, page({{100, 40}}), style) && close(layout.lockedPx(), original),
            "single outlier changed the lock");
    require(render(layout, larger, style) && close(layout.lockedPx(), original),
            "inconsistent candidates triggered correction");
    require(render(layout, small, style), "small sample after outlier did not render");
    require(render(layout, larger, style) && close(layout.lockedPx(), original),
            "separated samples were treated as consecutive");
    require(render(layout, nearLarger, style), "correction page did not render");
    const double raised = layout.lockedPx();
    require(raised > original * 1.3 && close(raised, layout.estimatePx(), 0.1),
            "two consistent larger samples did not correct size");
    require(render(layout, small, style) && close(layout.lockedPx(), raised),
            "normal dialogue corrected size downwards");
    require(render(layout, small, style, OcrUpdate::Refresh), "manual downward refresh failed");
    require(close(layout.lockedPx(), original, 0.1), "manual refresh did not lower size");
    require(render(layout, larger, style, OcrUpdate::Refresh), "manual upward refresh failed");
    require(close(layout.lockedPx(), raised * 30.0 / 31.0, 0.2), "manual refresh did not raise size");
    const double refreshed = layout.lockedPx();
    require(!render(layout, page({{100, 18}}, QString(200, QChar(0x65e5))), style, OcrUpdate::Refresh),
            "overflowing manual refresh was drawn");
    require(close(layout.lockedPx(), refreshed), "failed manual refresh changed the lock");
    require(!render(layout, {}, style, OcrUpdate::Refresh), "failed OCR produced an image");
    require(close(layout.lockedPx(), refreshed), "invalid refresh lost the lock");

    OcrLayout fit;
    require(render(fit, small, style), "fit setup failed");
    const double fitOriginal = fit.lockedPx();
    auto longLarge = page({{100, 30}}, QString(60, QChar(0x65e5)));
    require(render(fit, longLarge, style), "first correction candidate did not fit at old size");
    require(render(fit, longLarge, style), "failed correction did not fall back to old size");
    require(close(fit.lockedPx(), fitOriginal) && close(fit.sizePx(), fitOriginal),
            "unfittable larger candidate changed the lock");
}

void thresholds() {
    OcrStyle style;
    style.points = 72;
    OcrLayout layout;
    const auto observe = [&](int height, OcrUpdate update = OcrUpdate::Dialogue) {
        require(render(layout, page({{100, height}}), style, update), "threshold page failed");
        return layout.lockedPx();
    };
    const auto base = observe(20);
    require(observe(25) == base && observe(25) == base, "25% change corrected the lock");
    require(observe(26) == base && observe(26) > base, "30% threshold was not inclusive");
    require(observe(20, OcrUpdate::Refresh) == base, "failed to restore baseline");
    require(observe(30) == base && observe(34) == base, "inconsistent pair changed the lock");
    require(observe(20, OcrUpdate::Refresh) == base && observe(33) == base,
            "manual refresh left a stale candidate");
    require(observe(30) > base, "10% agreement threshold was not inclusive");
}

void unchangedUpdates() {
    OcrStyle style;
    style.points = 72;
    style.shadow = false;
    OcrLayout layout;
    auto small = page({{100, 18}});
    const auto larger = page({{100, 30}});
    require(render(layout, small, style), "initial page did not render");
    const double original = layout.lockedPx();
    require(render(layout, larger, style), "first correction candidate did not render");
    for (int i = 0; i < 3; ++i)
        require(render(layout, larger, style, OcrUpdate::Repaint) && close(layout.lockedPx(), original),
                "repaint advanced correction");
    Page empty;
    require(!render(layout, empty, style, OcrUpdate::Repaint), "empty repaint produced an image");
    require(render(layout, larger, style) && layout.lockedPx() > original * 1.3,
            "repaints interrupted consecutive dialogue candidates");

    layout.resetCalibration();
    require(render(layout, small, style), "reset initial page did not render");
    require(render(layout, larger, style), "first candidate did not render");
    require(!render(layout, empty, style), "empty dialogue produced an image");
    require(render(layout, larger, style) && close(layout.lockedPx(), original),
            "empty dialogue did not interrupt consecutive candidates");
}

void backgroundUpdates() {
    OcrStyle style;
    style.outlineWidth = 1;
    auto input = page({{100, 20}}, text, {480, 160});
    std::vector<myasr::core::Annotation> annotations(1);
    annotations[0].spans.push_back({0, 3, 1});
    OcrLayout layout;
    require(layout.render(input, style, 1, annotations), "background update setup failed");
    const auto initial = layout.image();
    const auto size = layout.sizePx();
    const auto estimate = layout.estimatePx();
    const QPointF point(45, 100);
    const auto hit = layout.hit(point);
    require(hit.first == 0, "background update setup missed the word");

    auto next = input;
    next.patch.fill(QColor("#304860"));
    require(layout.replacePatch(next.patch), "valid patch rejected");
    OcrLayout reference;
    require(reference.render(next, style, 1, annotations) && layout.image() == reference.image() &&
            layout.image() != initial, "patch update lost ink, effects or lookup marks");
    require(layout.hit(point) == hit && layout.sizePx() == size && layout.lockedPx() == size &&
            layout.estimatePx() == estimate, "background update changed text geometry or calibration");
    require(!layout.replacePatch({}) && !layout.replacePatch(next.patch.copy(0, 0, 32, 32)) &&
            layout.image() == reference.image(), "invalid patch changed the displayed page");
    require(layout.replacePatch(input.patch) && layout.image() == initial,
            "background updates accumulated pixels from older frames");

    style.ink = QColor("#11ac6a");
    require(layout.render(input, style, 1, annotations, OcrUpdate::Repaint) &&
            layout.replacePatch(next.patch) && reference.render(next, style, 1, annotations) &&
            layout.image() == reference.image(), "background update restored a previous style");
    require(!render(layout, {}, style, OcrUpdate::Repaint) && !layout.replacePatch(next.patch) &&
            layout.image().isNull() && layout.hit(point).first < 0, "patch revived a cleared page");
}

void resetAndLookup() {
    OcrStyle style;
    style.points = 72;
    style.shadow = false;
    OcrLayout layout;
    auto input = page({{100, 20}});
    input.patch.setPixelColor(1500, 400, QColor("#35709d"));
    std::vector<myasr::core::Annotation> annotations(1);
    annotations[0].spans.push_back({0, 3, 1});
    require(layout.render(input, style, 1, annotations), "annotated page did not render");
    const auto marked = layout.image();
    require(marked.pixelColor(1500, 400) == input.patch.pixelColor(1500, 400),
            "render altered unrelated repair pixels");
    const double original = layout.lockedPx();
    const QPointF point(45, 100);
    const auto target = layout.hit(point);
    require(target.first == 0, "word lookup did not hit text");
    style.lookupUnderline = false;
    require(layout.render(input, style, 1, annotations, OcrUpdate::Repaint), "plain repaint failed");
    require(layout.image() != marked && layout.hit(point) == target && close(layout.lockedPx(), original),
            "underline toggle changed sizing or hit testing");
    style.ink = QColor("#34ad8c");
    require(render(layout, input, style, OcrUpdate::Repaint) && close(layout.lockedPx(), original),
            "color change reset calibration");

    style.outlineWidth = 2;
    require(render(layout, input, style), "automatic outline did not render");
    const auto automatic = layout.image();
    const auto outlinedSize = layout.lockedPx();
    style.outlineColor = QColor("#ed1650");
    require(render(layout, input, style, OcrUpdate::Repaint), "custom outline did not render");
    require(layout.image() != automatic && layout.hit(point) == target &&
            close(layout.lockedPx(), outlinedSize), "outline color did not repaint without changing layout");
    style.outlineColor = QColor{};
    require(render(layout, input, style, OcrUpdate::Repaint) && layout.image() == automatic,
            "reset did not restore automatic outline");

    auto invalid = page({{100, 20}}, QStringLiteral("！"));
    for (int change = 0; change < 8; ++change) {
        OcrLayout sample;
        OcrStyle current;
        current.points = 72;
        current.shadow = false;
        require(render(sample, input, current), "reset setup failed");
        double dpr = 1;
        auto changed = invalid;
        switch (change) {
        case 0: current.points = 36; break;
        case 1: current.fontWeight = 400; break;
        case 2: current.letterSpacing = 1; break;
        case 3: dpr = 1.5; break;
        case 4: changed.patch = QImage(1600, 501, QImage::Format_ARGB32_Premultiplied); break;
        case 5: current.families = {QStringLiteral("Meiryo")}; break;
        case 6: current.outlineWidth = 1; break;
        case 7: current.shadow = true; break;
        }
        require(!render(sample, changed, current, OcrUpdate::Dialogue, dpr), "invalid post-reset sample rendered");
        require(sample.lockedPx() == 0, "geometry or font change did not reset calibration");
    }
    layout.resetCalibration();
    require(layout.lockedPx() == 0, "explicit reset left a lock");
}
}

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    try {
        initialAndMedian();
        stableAndOverflow();
        correctionAndRefresh();
        thresholds();
        unchangedUpdates();
        backgroundUpdates();
        resetAndLookup();
        std::cout << "OCR font sizing scenarios passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
