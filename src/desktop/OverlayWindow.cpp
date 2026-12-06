#include "desktop/OverlayWindow.h"
#include <QQmlContext>
#include <QQuickItem>
#include <QScreen>
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include <QCloseEvent>
#include <windows.h>
#include <algorithm>
using namespace myasr::desktop;

OverlayWindow::OverlayWindow(DesktopViewModel& model) : model_(model) {
    setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
    setTitle("MyASR");
    setColor(Qt::transparent);
    setResizeMode(SizeRootObjectToView);
    layoutTimer_.setSingleShot(true);
    connect(&layoutTimer_, &QTimer::timeout, this, &OverlayWindow::layout);
    connect(this, &QWindow::widthChanged, this, &OverlayWindow::layoutLater);
    connect(this, &QWindow::screenChanged, this, &OverlayWindow::followScreen);
    followScreen(screen());
}
void OverlayWindow::followScreen(QScreen* screen) {
    disconnect(screenGeometry_);
    if (screen)
        screenGeometry_ = connect(screen, &QScreen::availableGeometryChanged, this, &OverlayWindow::layoutLater);
    layoutLater();
}
bool OverlayWindow::initialize() {
    rootContext()->setContextProperty("desktop", &model_);
    rootContext()->setContextProperty("overlayHost", this);
    const QRect work = screen()->availableGeometry();
    const int width = std::min(800,work.width());
    setGeometry(work.x() + (work.width()-width)/2, work.bottom()-119, width, 120);
    setSource(QUrl("qrc:/desktop/Overlay.qml"));
    if (status() != Ready) return false;
    create();
    layout();
    return true;
}
void OverlayWindow::layoutLater() {
    if (!inSizeMove_) layoutTimer_.start(0);
}
void OverlayWindow::layout() {
    if (inSizeMove_ || !rootObject() || !screen()) return;
    const auto work = screen()->availableGeometry();
    const int w = std::clamp(width(), std::min(260,work.width()),work.width());
    const int h = std::clamp(qCeil(rootObject()->property("desiredHeight").toDouble()),
                             std::min(120,work.height()),work.height());
    const QRect next(std::clamp(x(),work.left(),work.right()-w+1),
                     std::clamp(y()+height()-h,work.top(),work.bottom()-h+1),w,h);
    if (geometry()!=next) setGeometry(next);
}
myasr::core::Geometry OverlayWindow::placement() const {
    auto work = screen()->availableGeometry();
    return {screen()->name().toStdString(),double(x()-work.left()),
            double(work.bottom()-geometry().bottom()),double(width())};
}
void OverlayWindow::restoreGeometry(const core::Geometry& g) {
    if (inSizeMove_) return; // The user is already choosing a placement.
    auto* target = QGuiApplication::primaryScreen();
    for (auto* candidate : QGuiApplication::screens())
        if (candidate->name().toStdString()==g.screenName) target = candidate;
    setScreen(target);
    auto work = target->availableGeometry();
    const int w = int(std::clamp(g.widthDip,double(std::min(260,work.width())),double(work.width())));
    const int left = int(std::clamp(g.leftDip,0.,double(work.width()-w)));
    const int gap = int(std::clamp(g.bottomGapDip,0.,double(std::max(0,work.height()-height()))));
    setGeometry(work.x()+left,work.bottom()-gap-height()+1,w,height());
    layoutLater();
}
bool OverlayWindow::event(QEvent* e) {
    if (e->type()==QEvent::Close) {
        static_cast<QCloseEvent*>(e)->ignore();
        if (isVisible()) model_.command(DesktopViewModel::ToggleVisible);
        return true;
    }
    const bool handled = QQuickView::event(e);
    if (e->type()==QEvent::PlatformSurface &&
        static_cast<QPlatformSurfaceEvent*>(e)->surfaceEventType()==QPlatformSurfaceEvent::SurfaceCreated) {
        auto hwnd = reinterpret_cast<HWND>(winId());
        SetWindowLongPtrW(hwnd,GWL_EXSTYLE,GetWindowLongPtrW(hwnd,GWL_EXSTYLE)|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW);
        SetWindowPos(hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_FRAMECHANGED);
    }
    return handled;
}
bool OverlayWindow::nativeEvent(const QByteArray& kind, void* message, qintptr* result) {
    auto* msg = static_cast<MSG*>(message);
    if (msg->message == WM_MOUSEACTIVATE) { *result = MA_NOACTIVATE; return true; }
    if (msg->message == WM_ENTERSIZEMOVE) {
        inSizeMove_ = true;
        layoutTimer_.stop();
    } else if (msg->message == WM_EXITSIZEMOVE) {
        inSizeMove_ = false;
        layout();
        emit placementChanged();
    }
    return QQuickView::nativeEvent(kind,message,result);
}
