#pragma once
#include "desktop/DesktopViewModel.h"
#include <QQuickView>
#include <QTimer>
namespace myasr::desktop {
class OverlayWindow : public QQuickView {
    Q_OBJECT
public:
    explicit OverlayWindow(DesktopViewModel&);
    bool initialize();
    void restoreGeometry(const core::Geometry&);
    Q_INVOKABLE void layoutLater();
    Q_INVOKABLE void moveOverlay() { startSystemMove(); }
    Q_INVOKABLE void resizeOverlay() { startSystemResize(Qt::RightEdge); }
    core::Geometry placement() const;
signals:
    void placementChanged();
protected:
    bool nativeEvent(const QByteArray&, void*, qintptr*) override;
    bool event(QEvent*) override;
private:
    void layout();
    void followScreen(QScreen*);
    DesktopViewModel& model_;
    QTimer layoutTimer_;
    bool inSizeMove_{};
    QMetaObject::Connection screenGeometry_;
};
}
