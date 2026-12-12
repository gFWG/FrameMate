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
    if (page.rows.empty() || page.patch.isNull()) return false;
    QFont font(style.families);
    font.setPixelSize(int(em));
    font.setWeight(QFont::Bold);
    font.setHintingPreference(QFont::PreferNoHinting);
    const auto size=page.patch.size();
    const auto& rows=page.rows;
    const auto center=[&](size_t i){ return QRectF(rows[i].ink).center().y(); };
    const bool bright=style.ink.lightness()>155;
    // Reserve the stroke, dots and the intervening half-lines for every row.
    double px=style.points*96./72.*dpr;
    for (size_t i=0; i<rows.size(); ++i) {
        const auto& row=rows[i];
        if (!page.patch.rect().contains(row.ink) || row.ink.x()<2) return false;
        const auto bounds=shape(font,row.text).boundingRect();
        if (bounds.isEmpty()) return false;
        const double top=i ? (center(i-1)+center(i))/2 : 0;
        const double bottom=i+1<rows.size() ? (center(i+1)+center(i))/2 : double(size.height());
        px=std::min({px,(size.width()-row.ink.x()-3)*em/bounds.width(),
                    (center(i)-top-3)*2*em/bounds.height(),
                    (bottom-center(i)-5)*2*em/bounds.height()});
    }
    if (px<12 || !std::isfinite(px)) return false;
    const double scale=px/em;
    auto layer=page.patch;
    QPainter painter(&layer);
    painter.setRenderHint(QPainter::Antialiasing);
    std::vector<Target> targets;
    const auto outline=bright ? QColor(22,18,38) : QColor(255,255,255,195);
    const auto stroke=std::min(5.,px*(bright ? .115 : .085));
    for (size_t i=0; i<rows.size(); ++i) {
        const auto& row=rows[i];
        auto adjusted=font;
        auto path=shape(font,row.text);
        const double tracking=(row.ink.width()/scale-path.boundingRect().width())/
                              std::max<qsizetype>(1,row.text.size()-1);
        if (std::abs(tracking)<1.5) {
            adjusted.setLetterSpacing(QFont::AbsoluteSpacing,tracking);
            path=shape(adjusted,row.text);
        }
        const auto bounds=path.boundingRect();
        const double x=row.ink.x()-scale*bounds.x();
        QTransform transform;
        transform.translate(x,center(i)-scale*bounds.center().y());
        transform.scale(scale,scale);
        const auto glyph=transform.map(path);
        const auto rect=glyph.boundingRect();
        if (!QRectF(layer.rect()).contains(rect.adjusted(-stroke/2,-stroke/2,stroke/2,5))) return false;
        painter.strokePath(glyph,QPen(outline,stroke,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        painter.fillPath(glyph,style.ink);
        auto layout=std::make_unique<QTextLayout>(row.text,adjusted);
        layout->setCacheEnabled(true);
        layout->beginLayout();
        auto line=layout->createLine();
        if (!line.isValid()) return false;
        line.setNumColumns(int(row.text.size()));
        layout->endLayout();
        if (i<annotations.size()) {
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
