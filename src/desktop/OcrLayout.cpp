#include "desktop/OcrLayout.h"
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <utility>

namespace myasr::desktop {
namespace {
constexpr double em = 100.;
constexpr double minPx = 12.;

bool atLeast(double value, double threshold) {
    return value >= threshold || qFuzzyCompare(value, threshold);
}

struct MeasuredRow {
    QPainterPath path;
    QRectF bounds;
    double left, center;
};

bool reliable(const QString& text) {
    int letters = 0;
    for (auto it = text.cbegin(); it != text.cend();) {
        const auto ch = *it++;
        char32_t code = ch.unicode();
        if (ch.isHighSurrogate() && it != text.cend() && it->isLowSurrogate())
            code = QChar::surrogateToUcs4(ch, *it++);
        if (QChar::isLetterOrNumber(code) && ++letters >= 3) return true;
    }
    return false;
}

double median(std::vector<double>& samples) {
    if (samples.empty()) return 0;
    std::sort(samples.begin(), samples.end());
    return (samples[(samples.size() - 1) / 2] + samples[samples.size() / 2]) / 2;
}
}

void OcrLayout::resetCalibration() {
    lockedPx_ = pendingPx_ = estimatePx_ = 0;
}

bool OcrLayout::render(const ocr::Page& page, const OcrStyle& style, double dpr,
                       const std::vector<core::Annotation>& annotations, OcrUpdate update) {
    foreground_ = {};
    image_ = {};
    targets_.clear();
    px_ = 0;
    const auto size = page.patch.size();
    const auto& rows = page.rows;
    if (!std::isfinite(style.points) || style.points <= 0 || !std::isfinite(dpr) || dpr <= 0)
        return false;
    const CalibrationKey key{style.families, style.points, style.fontWeight, style.letterSpacing,
                             style.outlineWidth, style.shadow, dpr, size.isEmpty() ? key_.region : size};
    if (key_ != key) {
        key_ = key;
        resetCalibration();
        // A settings or DPI change can reflow a still-visible page.
        update = OcrUpdate::Dialogue;
    }
    const bool observe = update != OcrUpdate::Repaint;
    const double previous = observe ? std::exchange(pendingPx_, 0.) : 0.;
    if (observe) estimatePx_ = 0;
    if (rows.empty() || page.patch.isNull()) return false;
    QFont font(style.families);
    font.setPixelSize(int(em));
    font.setWeight(static_cast<QFont::Weight>(style.fontWeight));
    const double requestedPx = style.points * 96. / 72. * dpr;
    font.setLetterSpacing(QFont::AbsoluteSpacing, style.letterSpacing * dpr * em / requestedPx);
    font.setHintingPreference(QFont::PreferNoHinting);

    std::vector<MeasuredRow> measured;
    measured.reserve(rows.size());
    std::vector<double> samples;
    for (const auto& row : rows) {
        if (!page.patch.rect().contains(row.ink) || row.ink.x() < 1) return false;
        QPainterPath path;
        path.addText(0, 0, font, row.text);
        const auto bounds = path.boundingRect();
        if (bounds.isEmpty()) return false;
        if (observe && reliable(row.text)) {
            const double sample = em * row.ink.height() / bounds.height();
            if (sample >= minPx && std::isfinite(sample)) samples.push_back(sample);
        }
        measured.push_back({std::move(path), bounds, double(row.ink.x()), QRectF(row.ink).center().y()});
    }
    // Preserve the real row centers. Reserve room for dots even before lookup
    // completes, so delayed annotations cannot invalidate a displayed page.
    const auto fits = [&](double px) {
        if (px < minPx || !std::isfinite(px)) return false;
        const double scale = px / em;
        const double stroke = style.outlineWidth * dpr * px / requestedPx;
        const double effect = stroke + (style.shadow ? dpr * px / requestedPx : 0.);
        double bottom = 0;
        for (const auto& row : measured) {
            const double half = row.bounds.height() * scale / 2;
            if (row.left < stroke || row.left + row.bounds.width() * scale + effect > size.width() ||
                row.center - half - stroke < bottom) return false;
            bottom = row.center + half + std::max(5., effect);
        }
        return bottom <= size.height();
    };

    const auto fitAtMost = [&](double target) {
        if (target < minPx || !std::isfinite(target)) return 0.;
        if (fits(target)) return target;
        if (!fits(minPx)) return 0.;
        double lo = minPx;
        double hi = target;
        for (int i = 0; i < 18; ++i) {
            const double mid = (lo + hi) / 2;
            if (fits(mid)) lo = mid;
            else hi = mid;
        }
        return lo;
    };

    double base = lockedPx_;
    if (observe) {
        estimatePx_ = median(samples);
        const double candidate = std::min(estimatePx_, requestedPx);
        if (!lockedPx_ || update == OcrUpdate::Refresh) {
            if (fitAtMost(candidate) >= minPx) base = candidate;
        } else if (atLeast(candidate, lockedPx_ * 1.30)) {
            const bool consistent = previous > 0 &&
                atLeast(std::min(previous, candidate) * 1.10, std::max(previous, candidate));
            if (consistent && fits(candidate)) base = candidate;
            else pendingPx_ = candidate;
        }
    }
    const double px = fitAtMost(std::min(requestedPx, base));
    if (px < minPx) return false;

    const bool bright = style.ink.lightness() > 155;
    const double scale = px / em;
    // Cache the ink, effects and lookup marks together for background-only updates.
    QImage layer(size, QImage::Format_ARGB32_Premultiplied);
    if (layer.isNull()) return false;
    layer.fill(Qt::transparent);
    QPainter painter(&layer);
    painter.setRenderHint(QPainter::Antialiasing);
    std::vector<Target> targets;
    const auto outline=style.outlineColor.isValid() ? style.outlineColor :
        (bright ? QColor(22,18,38) : QColor(255,255,255,195));
    const auto stroke=style.outlineWidth*dpr*2*px/requestedPx;
    const auto shadowOffset=dpr*px/requestedPx;
    for (size_t i=0; i<rows.size(); ++i) {
        const auto& row=rows[i];
        const auto& path=measured[i].path;
        const auto& bounds=measured[i].bounds;
        const double x=row.ink.x()-scale*bounds.x();
        QTransform transform;
        transform.translate(x,measured[i].center-scale*bounds.center().y());
        transform.scale(scale,scale);
        const auto glyph=transform.map(path);
        const auto rect=glyph.boundingRect();
        if (style.shadow) {
            auto shadow=glyph;
            shadow.translate(shadowOffset,shadowOffset);
            painter.fillPath(shadow,bright ? QColor(0,0,0,180) : QColor(255,255,255,180));
        }
        if (stroke>0)
            painter.strokePath(glyph,QPen(outline,stroke,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        painter.fillPath(glyph,style.ink);
        auto layout=std::make_unique<QTextLayout>(row.text,font);
        layout->setCacheEnabled(true);
        layout->beginLayout();
        auto line=layout->createLine();
        if (!line.isValid()) return false;
        line.setNumColumns(int(row.text.size()));
        layout->endLayout();
        if (style.lookupUnderline && i<annotations.size()) {
            const double y=rect.bottom()+3;
            painter.setPen(Qt::NoPen);
            for (const auto& span:annotations[i].spans) {
                if (span.begin16>=span.end16 || span.end16>row.text.size()) continue;
                const double begin=x+scale*line.cursorToX(span.begin16);
                const double end=x+scale*line.cursorToX(span.end16);
                for (double dot=std::max(1.6,begin+2); dot<std::min(end-1,size.width()-1.5); dot+=4) {
                    painter.setBrush(bright ? QColor(57,41,46,205) : Qt::white);
                    painter.drawEllipse(QPointF(dot,y),1.55,1.55);
                    painter.setBrush(bright ? QColor("#ffd166") : QColor("#925210"));
                    painter.drawEllipse(QPointF(dot,y),1.,1.);
                }
            }
        }
        targets.push_back({std::move(layout),rect,x});
    }
    painter.end();
    foreground_ = std::move(layer);
    if (!replacePatch(page.patch)) {
        foreground_ = {};
        return false;
    }
    targets_=std::move(targets);
    px_ = px;
    lockedPx_ = base;
    return true;
}

bool OcrLayout::replacePatch(const QImage& patch) {
    if (foreground_.isNull() || patch.size() != foreground_.size()) return false;
    auto combined = patch;
    QPainter painter(&combined);
    if (!painter.isActive()) return false;
    painter.drawImage(0, 0, foreground_);
    painter.end();
    image_ = std::move(combined);
    return true;
}

std::pair<int,int> OcrLayout::hit(QPointF pixel) const {
    for (size_t i=0; i<targets_.size(); ++i) {
        const auto& target=targets_[i];
        if (!target.bounds.adjusted(-1,-1,1,4).contains(pixel)) continue;
        const auto line=target.layout->lineAt(0);
        const int pos=line.xToCursor((pixel.x()-target.left)*em/px_,QTextLine::CursorOnCharacter);
        const auto text=target.layout->text();
        if (pos<0 || pos>=text.size() || text[pos].isSpace()) continue;
        return {int(i),pos-int(pos>0 && text[pos].isLowSurrogate() && text[pos-1].isHighSurrogate())};
    }
    return {-1,-1};
}
}
