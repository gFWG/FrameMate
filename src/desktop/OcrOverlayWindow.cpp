#include "desktop/OcrOverlayWindow.h"
#include "desktop/DesktopViewModel.h"

#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QQmlContext>
#include <QQuickPaintedItem>
#include <QScreen>
#include <QSGRendererInterface>
#include <windows.h>
#include <windowsx.h>

namespace myasr::desktop {
class OcrCanvas : public QQuickPaintedItem {
public:
    using QQuickPaintedItem::QQuickPaintedItem;
    QImage image;
    void paint(QPainter* p) override {
        if (!image.isNull()) p->drawImage(boundingRect(),image);
    }
};

// Qt's software renderer uses a layered window: even fully transparent pixels
// must receive clicks. This sibling has no backing bitmap and never activates.
struct OcrOverlayWindow::Input {
    OcrOverlayWindow& host;
    HWND hwnd{};
    explicit Input(OcrOverlayWindow& window) : host(window) {
        WNDCLASSW cls{};
        cls.lpfnWndProc=procedure;
        cls.hInstance=GetModuleHandleW(nullptr);
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        cls.lpszClassName=L"MyASR.OcrInput";
        if (!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        hwnd=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
            cls.lpszClassName,L"",WS_POPUP,0,0,0,0,nullptr,nullptr,cls.hInstance,this);
    }
    ~Input() { if (hwnd) DestroyWindow(hwnd); }
    static LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
        auto* input=reinterpret_cast<Input*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if (msg==WM_NCCREATE) {
            input=static_cast<Input*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(input));
        }
        if (!input) return DefWindowProcW(hwnd,msg,w,l);
        auto& view=input->host;
        const auto local=QPointF(GET_X_LPARAM(l),GET_Y_LPARAM(l))/view.devicePixelRatio();
        switch(msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&track);
            view.point(local);
            return 0;
        }
        case WM_MOUSELEAVE: view.leave(); return 0;
        case WM_LBUTTONUP: case WM_RBUTTONUP: view.click(local,msg==WM_RBUTTONUP); return 0;
        case WM_MOUSEWHEEL: view.wheel(GET_WHEEL_DELTA_WPARAM(w)); return 0;
        default: return DefWindowProcW(hwnd,msg,w,l);
        }
    }
};

OcrOverlayWindow::OcrOverlayWindow(DesktopViewModel& desktop) : desktop_(desktop) {
    setFlags(Qt::Tool|Qt::FramelessWindowHint|Qt::WindowStaysOnTopHint|Qt::WindowDoesNotAcceptFocus);
    setColor(Qt::transparent);
    setResizeMode(SizeRootObjectToView);
    setObjectName("ocrOverlay");
    rootContext()->setContextProperty("desktop",&desktop_);
    rootContext()->setContextProperty("ocrHost",this);
    setSource(QUrl("qrc:/desktop/OcrSurface.qml"));
    if (!rootObject()) return;
    canvas_=new OcrCanvas(rootObject());
    canvas_->setZ(-1);
    menu_=rootObject()->findChild<QQuickWindow*>("ocrMenu");
    card_=rootObject()->findChild<QQuickWindow*>("wordTipWindow");
    if (card_) {
        card_->installEventFilter(this);
        viewport_=card_->findChild<QQuickItem*>("wordTipViewport");
    }
    leaveTimer_.setSingleShot(true);
    connect(&leaveTimer_,&QTimer::timeout,this,&OcrOverlayWindow::dismissTip);
    connect(this,&QWindow::widthChanged,this,[this]{canvas_->setWidth(width());});
    connect(this,&QWindow::heightChanged,this,[this]{canvas_->setHeight(height());});
    // A software backing store can round the DIP origin and extent again on
    // upload. Align it to the physical input surface once the bitmap is ready.
    connect(this,&QQuickWindow::frameSwapped,this,[this] {
        if (!input_ || !isVisible() || screenPx_.isEmpty()) return;
        const auto hwnd=reinterpret_cast<HWND>(winId());
        RECT r{};
        if (!GetWindowRect(hwnd,&r) || QRect(r.left,r.top,r.right-r.left,r.bottom-r.top)==screenPx_) return;
        SetWindowPos(hwnd,nullptr,screenPx_.x(),screenPx_.y(),screenPx_.width(),screenPx_.height(),
                     SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOREDRAW);
    },Qt::QueuedConnection);
}
OcrOverlayWindow::~OcrOverlayWindow() {
    suspend();
    if (card_) card_->removeEventFilter(this);
    setSource({});
}
void OcrOverlayWindow::focusless(QWindow* window) {
    auto hwnd=reinterpret_cast<HWND>(window->winId());
    SetWindowLongPtrW(hwnd,GWL_EXSTYLE,GetWindowLongPtrW(hwnd,GWL_EXSTYLE)|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW);
    SetWindowPos(hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE|SWP_NOACTIVATE);
}
bool OcrOverlayWindow::present(QRect rect) {
    if (!canvas_ || !menu_ || !card_ || rect.isEmpty()) return false;
    if (rect==screenPx_ && isVisible()) return true;
    dismissTip();
    menu_->hide();
    screenPx_=rect;
    auto* target=screen();
    for (auto* s:QGuiApplication::screens()) {
        const auto area=s->geometry();
        if (QRect(area.topLeft(),area.size()*s->devicePixelRatio()).contains(rect.center())) {
            target=s;
            break;
        }
    }
    setScreen(target);
    const auto origin=target->geometry().topLeft();
    const auto dpr=target->devicePixelRatio();
    setGeometry(QRect(origin+(rect.topLeft()-origin)/dpr,rect.size()/dpr));
    create();
    focusless(this);
    show();
    auto place=[&](HWND hwnd) {
        return hwnd && SetWindowPos(hwnd,HWND_TOPMOST,rect.x(),rect.y(),rect.width(),rect.height(),
                                    SWP_NOACTIVATE|SWP_SHOWWINDOW);
    };
    if (!place(reinterpret_cast<HWND>(winId()))) { suspend(); return false; }
    if (rendererInterface()->graphicsApi()==QSGRendererInterface::Software) {
        if (!input_) input_=std::make_unique<Input>(*this);
        if (!place(input_->hwnd)) { suspend(); return false; }
    }
    canvas_->setSize(size());
    reflow();
    return true;
}
void OcrOverlayWindow::suspend() {
    if (input_ && input_->hwnd) ShowWindow(input_->hwnd,SW_HIDE);
    if (menu_) menu_->hide();
    dismissTip();
    hide();
    screenPx_={};
    hovering_=false;
    hoveredButton_={};
    emit buttonChanged();
    setPage({},{},OcrUpdate::Repaint);
}
void OcrOverlayWindow::setContentVisible(bool visible) {
    content_=visible;
    if (!visible) dismissTip();
    emit buttonChanged();
    draw();
}
void OcrOverlayWindow::setStyle(OcrStyle style) {
    if (style_==style) return;
    style_=std::move(style);
    reflow();
}
void OcrOverlayWindow::setPage(ocr::Page page,std::vector<core::Annotation> annotations,OcrUpdate update) {
    page_=std::move(page);
    words_=std::move(annotations);
    reflow(update);
}
void OcrOverlayWindow::replacePatch(const QImage& patch) {
    if (patch.isNull() || patch.size() != page_.patch.size()) return;
    page_.patch = patch; // A later style or DPI change must use the latest background.
    if (layout_.replacePatch(patch) && content_) draw();
}
void OcrOverlayWindow::reflow(OcrUpdate update) {
    dismissTip();
    layout_.render(page_,style_,devicePixelRatio(),words_,update);
    // Keep both targets in place while recognition clears and replaces the page.
    const int w=std::clamp((width()-2)/2,0,25);
    const int h=std::min(height(),25);
    button_=QRect(width()-w,0,w,h);
    refresh_=QRect(width()-2*w-2,0,w,h);
    emit buttonChanged();
    draw();
}
void OcrOverlayWindow::draw() {
    if (!canvas_) return;
    canvas_->image=content_ ? layout_.image() : QImage{};
    canvas_->update();
}
void OcrOverlayWindow::dismissTip() {
    leaveTimer_.stop();
    if (tip_.isEmpty()) return;
    tip_.clear();
    emit wordTipChanged();
}
void OcrOverlayWindow::point(QPointF local) {
    const QRect hovered=QRectF(button_).contains(local) ? button_ :
                        QRectF(refresh_).contains(local) ? refresh_ : QRect{};
    if (!hovering_ || hoveredButton_!=hovered) {
        hovering_=true;
        hoveredButton_=hovered;
        emit buttonChanged();
    }
    if (!content_ || menu_->isVisible()) return;
    if (!hovered.isEmpty()) { dismissTip(); return; }
    const auto [row,pos]=layout_.hit(local*devicePixelRatio());
    QVariantMap word;
    if (row>=0 && row<int(words_.size()))
        word=desktop_.lookup(page_.rows[row].text,words_[row],pos);
    if (word.isEmpty()) {
        if (!tip_.isEmpty() && !leaveTimer_.isActive()) leaveTimer_.start(220);
        return;
    }
    leaveTimer_.stop();
    if (tip_.value("line").toInt()==row && tip_.value("begin16")==word["begin16"]) return;
    word["x"]=local.x();
    word["y"]=local.y();
    word["line"]=row;
    tip_=std::move(word);
    emit wordTipChanged();
}
void OcrOverlayWindow::leave() {
    hovering_=false;
    hoveredButton_={};
    emit buttonChanged();
    leaveTimer_.start(220);
}
void OcrOverlayWindow::wheel(int angle) {
    if (!viewport_ || tip_.isEmpty()) return;
    const double end=viewport_->property("contentHeight").toDouble()-viewport_->height();
    if (end>0) viewport_->setProperty("contentY",std::clamp(viewport_->property("contentY").toDouble()
                                                          -angle/120.*48.,0.,end));
}
void OcrOverlayWindow::openMenu(QPointF local) {
    dismissTip();
    const auto anchor=mapToGlobal(local.toPoint());
    const QRect work=desktop_.screenWorkArea(anchor).toRect();
    const auto sz=menu_->size().boundedTo(work.size());
    menu_->setScreen(screen());
    menu_->setGeometry(QRect(QPoint(std::clamp(anchor.x(),work.x(),work.right()+1-sz.width()),
                                    std::clamp(anchor.y(),work.y(),work.bottom()+1-sz.height())),sz));
    focusless(menu_);
    menu_->show();
    focusless(menu_);
}
void OcrOverlayWindow::click(QPointF local,bool right) {
    if (!isVisible()) return;
    if (right) { openMenu(local); return; }
    if (menu_->isVisible()) { menu_->hide(); return; }
    if (showButton() && QRectF(button_).contains(local)) { openMenu(local); return; }
    if (showButton() && QRectF(refresh_).contains(local)) { emit refreshRequested(); return; }
    if (content_ && layout_.hit(local*devicePixelRatio()).first>=0) return;
    emit toggleRequested();
}
void OcrOverlayWindow::menuAction(int action) {
    if (!isVisible()) return;
    switch (action) {
    case 0: emit calibrateRequested(); break;
    case 1: emit pauseRequested(); break;
    case 2: desktop_.command(DesktopViewModel::Settings); break;
    case 3: desktop_.command(DesktopViewModel::Quit); break;
    }
}
bool OcrOverlayWindow::event(QEvent* e) {
    if (!canvas_) return QQuickView::event(e);
    switch(e->type()) {
    case QEvent::MouseButtonRelease: {
        auto* m=static_cast<QMouseEvent*>(e);
        if (m->button()==Qt::LeftButton || m->button()==Qt::RightButton)
            click(m->position(),m->button()==Qt::RightButton);
        return true;
    }
    case QEvent::Enter: point(static_cast<QEnterEvent*>(e)->position()); break;
    case QEvent::MouseMove: point(static_cast<QMouseEvent*>(e)->position()); break;
    case QEvent::Leave: leave(); break;
    case QEvent::Wheel: wheel(static_cast<QWheelEvent*>(e)->angleDelta().y()); return true;
    case QEvent::DevicePixelRatioChange: reflow(); break;
    default: break;
    }
    return QQuickView::event(e);
}
bool OcrOverlayWindow::eventFilter(QObject* obj,QEvent* e) {
    if (obj==card_) {
        if (e->type()==QEvent::Show) focusless(card_);
        if (e->type()==QEvent::Enter || e->type()==QEvent::MouseMove) leaveTimer_.stop();
        if (e->type()==QEvent::Leave) leaveTimer_.start(220);
    }
    return QQuickView::eventFilter(obj,e);
}
bool OcrOverlayWindow::nativeEvent(const QByteArray& type,void* message,qintptr* result) {
    const auto* event=static_cast<MSG*>(message);
    if (event->message==WM_MOUSEACTIVATE) {
        *result=MA_NOACTIVATE;
        return true;
    }
    return QQuickView::nativeEvent(type,message,result);
}
}
