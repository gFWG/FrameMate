#include "desktop/OcrLayout.h"
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace myasr::desktop {
namespace {
constexpr double em=100.;
QPainterPath shape(const QFont& font,const QString& text) {
    QPainterPath path;
    path.addText(0,0,font,text);
    return path;
}
}

bool OcrLayout::render(const ocr::Page& page,const OcrStyle& style,double dpr,
                       const std::vector<core::Annotation>& annotations) {
    image_={};
    targets_.clear();
    px_=0;
    if (page.rows.empty() || page.patch.isNull() || !std::isfinite(style.points) ||
        style.points<=0 || !std::isfinite(dpr) || dpr<=0) return false;
    QFont font(style.families);
    font.setPixelSize(int(em));
    font.setWeight(static_cast<QFont::Weight>(style.fontWeight));
    // Shape at a fixed em size so the same font and spacing drive both the
    // painted paths and the retained text layouts used for hit testing.
    const double requestedPx=style.points*96./72.*dpr;
    font.setLetterSpacing(QFont::AbsoluteSpacing,style.letterSpacing*dpr*em/requestedPx);
    font.setHintingPreference(QFont::PreferNoHinting);
    const auto size=page.patch.size();
    const auto& rows=page.rows;
    const auto center=[&](size_t i){ return QRectF(rows[i].ink).center().y(); };
    const bool bright=style.ink.lightness()>155;
    // Reserve the stroke, dots and the intervening half-lines for every row.
    double px=requestedPx;
    const double effectMargin=style.outlineWidth*dpr+(style.shadow ? dpr : 0);
    for (size_t i=0; i<rows.size(); ++i) {
        const auto& row=rows[i];
        if (!page.patch.rect().contains(row.ink) || row.ink.x()<2) return false;
        const auto bounds=shape(font,row.text).boundingRect();
        if (bounds.isEmpty()) return false;
        const double top=i ? (center(i-1)+center(i))/2 : 0;
        const double bottom=i+1<rows.size() ? (center(i+1)+center(i))/2 : double(size.height());
        px=std::min({px,(size.width()-row.ink.x()-3-effectMargin)*em/bounds.width(),
                    (center(i)-top-3-effectMargin)*2*em/bounds.height(),
                    (bottom-center(i)-5-effectMargin)*2*em/bounds.height()});
    }
    if (px<12 || !std::isfinite(px)) return false;
    const double scale=px/em;
    auto layer=page.patch;
    QPainter painter(&layer);
    painter.setRenderHint(QPainter::Antialiasing);
    std::vector<Target> targets;
    const auto outline=bright ? QColor(22,18,38) : QColor(255,255,255,195);
    const auto stroke=style.outlineWidth*dpr*2*px/requestedPx;
    const auto shadowOffset=dpr*px/requestedPx;
    for (size_t i=0; i<rows.size(); ++i) {
        const auto& row=rows[i];
        auto path=shape(font,row.text);
        const auto bounds=path.boundingRect();
        const double x=row.ink.x()-scale*bounds.x();
        QTransform transform;
        transform.translate(x,center(i)-scale*bounds.center().y());
        transform.scale(scale,scale);
        const auto glyph=transform.map(path);
        const auto rect=glyph.boundingRect();
        if (!QRectF(layer.rect()).contains(rect.adjusted(-stroke/2,-stroke/2,
                stroke/2+(style.shadow ? shadowOffset : 0),
                std::max(5.,stroke/2+(style.shadow ? shadowOffset : 0))))) return false;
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
                    painter.setBrush(bright ? QColor(11,28,51,205) : Qt::white);
                    painter.drawEllipse(QPointF(dot,y),1.55,1.55);
                    painter.setBrush(bright ? QColor("#99fbef") : QColor("#096896"));
                    painter.drawEllipse(QPointF(dot,y),1.,1.);
                }
            }
        }
        targets.push_back({std::move(layout),rect,x});
    }
    painter.end();
    image_=std::move(layer);
    targets_=std::move(targets);
    px_=px;
    return true;
}

bool OcrLayout::intersects(const QRectF& area) const {
    return std::any_of(targets_.begin(),targets_.end(),[&](const Target& target) {
        return target.bounds.adjusted(-3,-3,3,5).intersects(area);
    });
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
