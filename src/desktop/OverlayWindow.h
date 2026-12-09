#pragma once
#include "desktop/DesktopViewModel.h"
#include "desktop/WordHitTest.h"
#include <array>
#include <QQuickItem>
#include <QQuickView>
#include <QTimer>

class QWheelEvent;

namespace myasr::desktop {
class OverlayWindow : public QQuickView {
    Q_OBJECT
    Q_PROPERTY(QVariantMap wordTip READ wordTip NOTIFY wordTipChanged)
public:
    explicit OverlayWindow(DesktopViewModel&);
    bool initialize();
    void trackCaption(const core::CaptionSnapshot&,const core::HistoryStore&,std::optional<core::RunKey>);
    void observeFrames(core::Metrics&);
    void restoreGeometry(const core::Geometry&);
    Q_INVOKABLE void layoutLater();
    Q_INVOKABLE void invalidateWordHover();
    Q_INVOKABLE void presentCaptionMenu(QQuickItem* content, QSizeF implicitSize);
    QVariantMap wordTip() const { return wordTip_; }
    void clearWordHover();
    Q_INVOKABLE void moveOverlay() { startSystemMove(); }
    Q_INVOKABLE void resizeOverlay() { startSystemResize(Qt::RightEdge); }
    core::Geometry placement() const;
signals:
    void placementChanged();
    void wordTipChanged();
protected:
    bool nativeEvent(const QByteArray&, void*, qintptr*) override;
    bool event(QEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;
private:
    void layout();
    void followScreen(QScreen*);
    QVariantMap wordAtPointer();
    bool rehitWord();
    bool scrollWordTip(QWheelEvent&);
    void setWordTip(QVariantMap);
    struct CaptionHitTarget {
        QQuickItem* viewport{};
        QQuickItem* text{};
        WordHitTest hit;
    };
    struct RenderState;
    std::shared_ptr<RenderState> render_;
    DesktopViewModel& model_;
    QTimer layoutTimer_, hoverTimer_, hoverLeaveTimer_;
    std::array<CaptionHitTarget, 2> captionTargets_;
    QQuickItem* wordTipViewport_{};
    QQuickWindow* wordTipWindow_{};
    std::optional<QPointF> pointerGlobal_;
    std::optional<QPointF> wordGlobal_;
    QVariantMap wordTip_;
    bool inSizeMove_{};
    QMetaObject::Connection screenGeometry_;
};
}
