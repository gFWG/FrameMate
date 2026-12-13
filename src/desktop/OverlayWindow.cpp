#include "desktop/OverlayWindow.h"
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickTextDocument>
#include <QMouseEvent>
#include <QStyleHints>
#include <QWheelEvent>
#include <QScreen>
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include <windows.h>
#include <algorithm>
#include <map>
#include <set>
using namespace myasr::desktop;

struct OverlayWindow::RenderState {
    struct Frame {
        core::TurnKey turn;
        bool final;
        uint64_t revision;
        std::optional<core::SourceSpan> source;
        auto key() const { return std::tuple{turn,final,revision}; }
    };
    // GUI writes pending. beforeSynchronizing runs with the GUI thread blocked.
    std::array<std::optional<Frame>,2> pending, synchronized;
    std::set<core::TurnKey> history;
    std::optional<core::RunKey> active;
    struct Seen { std::optional<uint64_t> draft; bool final{}; };
    std::map<core::TurnKey,Seen> presented;
    core::Metrics* metrics{};
};
static int64_t qpc100ns() {
    LARGE_INTEGER ticks,frequency;
    QueryPerformanceCounter(&ticks);
    QueryPerformanceFrequency(&frequency);
    return ticks.QuadPart/frequency.QuadPart*10000000 +
           ticks.QuadPart%frequency.QuadPart*10000000/frequency.QuadPart;
}
void OverlayWindow::observeFrames(core::Metrics& metrics) { render_->metrics=&metrics; }
void OverlayWindow::trackCaption(const core::CaptionSnapshot& view,const core::HistoryStore& history,
                                 std::optional<core::RunKey> active) {
    render_->history.clear();
    for(const auto& entry:history.entries()) render_->history.insert(entry.origin);
    render_->active=active;
    for(size_t i=0;i<captionTargets_.size();++i) {
        const auto& line=i ? view.preview : view.main;
        auto* text=captionTargets_[i].text;
        auto& pending=render_->pending[i];
        if(!line || !text || !text->isVisible() || text->property("text").toString()!=QString::fromStdString(line->text)) {
            pending.reset();
            continue;
        }
        RenderState::Frame frame{line->turn,!line->draft,line->revision,line->source};
        if(!pending || pending->key()!=frame.key()) {
            pending=std::move(frame);
            update(); // Consecutive turns can have identical visible text.
        }
    }
}
OverlayWindow::OverlayWindow(DesktopViewModel& model)
    : render_(std::make_shared<RenderState>()), model_(model) {
    connect(this,&QQuickWindow::beforeSynchronizing,this,[s=render_] {
        s->synchronized=s->pending;
        std::erase_if(s->presented,[&](const auto& entry){
            return entry.first.run!=s->active && !s->history.contains(entry.first);
        });
        // Retain all reviewable history plus the newest unresolved caption rows.
        auto transient=std::ranges::count_if(s->presented,[&](const auto& entry){
            return !s->history.contains(entry.first);
        });
        for(auto it=s->presented.begin();transient>core::maxPendingCaptionTurns;) {
            if(s->history.contains(it->first)) { ++it; continue; }
            it=s->presented.erase(it); --transient;
        }
    },Qt::DirectConnection);
    connect(this,&QQuickWindow::frameSwapped,this,[s=render_] {
        if(!s->metrics) return;
        const auto stamp=qpc100ns();
        for(const auto& frame:s->synchronized) {
            if(!frame) continue;
            auto& seen=s->presented[frame->turn];
            if(frame->final) {
                if(seen.final) continue;
                seen.final=true;
            } else {
                if(seen.draft && *seen.draft>=frame->revision) continue;
                seen.draft=frame->revision;
            }
            auto us=frame->source && frame->source->endTime ? (stamp-frame->source->endTime->qpc100ns)/10 : -1;
            core::Measurement event{core::Milestone::Frame,frame->turn,frame->source,us,frame->revision,-1,-1,stamp};
            event.finalFrame=frame->final;
            s->metrics->record(event);
        }
    },Qt::DirectConnection);
    setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
    setTitle("FrameMate");
    setColor(Qt::transparent);
    setResizeMode(SizeRootObjectToView);
    layoutTimer_.setSingleShot(true);
    connect(&layoutTimer_, &QTimer::timeout, this, &OverlayWindow::layout);
    hoverTimer_.setSingleShot(true);
    connect(&hoverTimer_, &QTimer::timeout, this, &OverlayWindow::rehitWord);
    hoverLeaveTimer_.setSingleShot(true);
    connect(&hoverLeaveTimer_, &QTimer::timeout, this, &OverlayWindow::clearWordHover);
    connect(&model_, &DesktopViewModel::wordContextChanged, this, &OverlayWindow::invalidateWordHover);
    connect(this, &QWindow::widthChanged, this, &OverlayWindow::layoutLater);
    connect(this, &QWindow::screenChanged, this, &OverlayWindow::followScreen);
    followScreen(screen());
}
void OverlayWindow::followScreen(QScreen* screen) {
    disconnect(screenGeometry_);
    if (screen)
        screenGeometry_ = connect(screen, &QScreen::availableGeometryChanged, this, &OverlayWindow::layoutLater);
    layoutLater();
    invalidateWordHover();
}
bool OverlayWindow::initialize() {
    rootContext()->setContextProperty("desktop", &model_);
    rootContext()->setContextProperty("overlayHost", this);
    const QRect work = screen()->availableGeometry();
    const int width = std::clamp(qRound(work.width() * 0.88), std::min(260, work.width()), work.width());
    const int height = std::min(100, work.height());
    const int gap = std::min(42, work.height() - height);
    setGeometry(work.x() + (work.width() - width) / 2, work.bottom() - height - gap + 1, width, height);
    setSource(QUrl("qrc:/desktop/Overlay.qml"));
    if (status() != Ready) return false;
    captionTargets_[0].viewport = rootObject()->findChild<QQuickItem*>("mainPane");
    captionTargets_[0].text = rootObject()->findChild<QQuickItem*>("mainText");
    captionTargets_[1].viewport = rootObject()->findChild<QQuickItem*>("previewPane");
    captionTargets_[1].text = rootObject()->findChild<QQuickItem*>("previewText");
    wordTipWindow_ = rootObject()->findChild<QQuickWindow*>("wordTipWindow");
    if (wordTipWindow_) {
        wordTipWindow_->installEventFilter(this);
        wordTipViewport_ = wordTipWindow_->findChild<QQuickItem*>("wordTipViewport");
    }
    if (!wordTipViewport_) wordTipViewport_ = rootObject()->findChild<QQuickItem*>("wordTipViewport");
    create();
    layout();
    return true;
}
void OverlayWindow::setWordTip(QVariantMap tip) {
    if (wordTip_ == tip) return;
    wordTip_ = std::move(tip);
    emit wordTipChanged();
}
void OverlayWindow::clearWordHover() {
    pointerGlobal_.reset();
    wordGlobal_.reset();
    hoverTimer_.stop();
    hoverLeaveTimer_.stop();
    setWordTip({});
}
void OverlayWindow::invalidateWordHover() {
    if (!wordTip_.isEmpty()) {
        auto candidate = wordAtPointer();
        for (const auto* key : {"historyId", "version", "begin16", "end16", "preview"}) {
            if (wordTip_.value(key) != candidate.value(key)) {
                candidate.clear();
                break;
            }
        }
        setWordTip(std::move(candidate));
    }
    // Let layout and the model settle before acquiring a new target.
    if (pointerGlobal_) hoverTimer_.start(0);
}
QVariantMap OverlayWindow::wordAtPointer() {
    if (!isVisible() || !pointerGlobal_ || !rootObject()) return {};
    const auto point = mapFromGlobal(*pointerGlobal_);
    QVariantMap tip;
    if (rootObject()->contains(point)) {
        for (std::size_t i = 0; i < captionTargets_.size(); ++i) {
            auto& target = captionTargets_[i];
            if (!target.viewport || !target.text || !target.viewport->isVisible() ||
                !target.viewport->contains(target.viewport->mapFromScene(point))) continue;
            auto* quickDoc = target.text->property("textDocument").value<QQuickTextDocument*>();
            if (!quickDoc || !quickDoc->textDocument()) continue;
            const auto original = target.viewport->property("value").toString();
            const auto position = target.hit.at(*quickDoc->textDocument(), original,
                                                target.text->mapFromScene(point));
            tip = model_.wordAt(i == 1, original, position);
            if (!tip.isEmpty()) {
                tip.insert("x", point.x());
                tip.insert("y", point.y());
                break;
            }
        }
    }
    return tip;
}
bool OverlayWindow::rehitWord() {
    auto tip = wordAtPointer();
    const bool hit = !tip.isEmpty();
    if (hit) wordGlobal_ = pointerGlobal_;
    if (!hit && !wordTip_.isEmpty()) {
        if (!hoverLeaveTimer_.isActive()) hoverLeaveTimer_.start(220);
    } else {
        hoverLeaveTimer_.stop();
        setWordTip(std::move(tip));
    }
    return hit;
}
bool OverlayWindow::scrollWordTip(QWheelEvent& event) {
    if (!wordTipViewport_) return false;
    const auto lines = QGuiApplication::styleHints()->wheelScrollLines();
    const auto step = lines > 0 ? 16. * lines : wordTipViewport_->height();
    const auto pixels = event.pixelDelta().isNull()
        ? event.angleDelta().y() * (step / 120.)
        : event.pixelDelta().y();
    if (!pixels) return false;
    // Verify the hit at the wheel location before claiming the event from the caption.
    pointerGlobal_ = mapToGlobal(event.position());
    if (!rehitWord()) return false;
    const auto last = wordTipViewport_->property("contentHeight").toReal() - wordTipViewport_->height();
    if (last <= 0) return false;
    const auto current = wordTipViewport_->property("contentY").toReal();
    wordTipViewport_->setProperty("contentY", std::clamp(current - pixels, 0., last));
    event.accept();
    return true;
}
void OverlayWindow::layoutLater() {
    if (!inSizeMove_) layoutTimer_.start(0);
}
void OverlayWindow::layout() {
    if (inSizeMove_ || !rootObject() || !screen()) return;
    const auto work = screen()->availableGeometry();
    const int w = std::clamp(width(), std::min(260,work.width()),work.width());
    const int top = std::clamp(y(),work.top(),work.bottom()-std::min(100,work.height())+1);
    const int available = work.bottom()-top+1;
    const int h = std::clamp(qCeil(rootObject()->property("desiredHeight").toDouble()),
                             std::min(100,available),available);
    const QRect next(std::clamp(x(),work.left(),work.right()-w+1),
                     top,w,h);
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
    // Resolve the current content height before applying the legacy bottom gap.
    layout();
    auto work = target->availableGeometry();
    const int w = int(std::clamp(g.widthDip,double(std::min(260,work.width())),double(work.width())));
    const int left = int(std::clamp(g.leftDip,0.,double(work.width()-w)));
    const int gap = int(std::clamp(g.bottomGapDip,0.,double(std::max(0,work.height()-height()))));
    setGeometry(work.x()+left,work.bottom()-gap-height()+1,w,height());
    layoutLater();
}
void OverlayWindow::presentCaptionMenu(QQuickItem* content, QSizeF implicitSize) {
    auto* menu = content ? content->window() : nullptr;
    if (!menu || menu->transientParent() != this) return;
    // Qt 6.8 can shrink the popup's native window when placing it on a
    // different-DPI monitor. Reapply the content's size after placement.
    const auto work = menu->screen()->availableGeometry();
    const auto size = QSize(qCeil(implicitSize.width()), qCeil(implicitSize.height())).boundedTo(work.size());
    const int x = std::clamp(menu->x(), work.x(), work.x() + work.width() - size.width());
    const int y = std::clamp(menu->y(), work.y(), work.y() + work.height() - size.height());
    menu->setGeometry(QRect(QPoint(x, y), size));
    // Keep Qt's popup lifetime intact while placing it above our nonactivating overlay.
    const auto hwnd = reinterpret_cast<HWND>(menu->winId());
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_NOACTIVATE);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}
bool OverlayWindow::event(QEvent* e) {
    if (e->type() == QEvent::Wheel && scrollWordTip(*static_cast<QWheelEvent*>(e))) return true;
    const bool handled = QQuickView::event(e);
    switch (e->type()) {
    case QEvent::MouseMove:
        hoverLeaveTimer_.stop();
        pointerGlobal_ = mapToGlobal(static_cast<QMouseEvent*>(e)->position());
        rehitWord();
        break;
    case QEvent::Enter:
        hoverLeaveTimer_.stop();
        pointerGlobal_ = mapToGlobal(static_cast<QEnterEvent*>(e)->position());
        hoverTimer_.start(0);
        break;
    case QEvent::Leave:
        hoverLeaveTimer_.start(220);
        break;
    case QEvent::Hide:
        clearWordHover();
        break;
    case QEvent::Move:
    case QEvent::Resize:
    case QEvent::DevicePixelRatioChange:
        invalidateWordHover();
        break;
    default:
        break;
    }
    if (e->type()==QEvent::PlatformSurface &&
        static_cast<QPlatformSurfaceEvent*>(e)->surfaceEventType()==QPlatformSurfaceEvent::SurfaceCreated) {
        auto hwnd = reinterpret_cast<HWND>(winId());
        SetWindowLongPtrW(hwnd,GWL_EXSTYLE,GetWindowLongPtrW(hwnd,GWL_EXSTYLE)|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW);
        SetWindowPos(hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_FRAMECHANGED);
    }
    return handled;
}
bool OverlayWindow::eventFilter(QObject* watched, QEvent* e) {
    if (watched == wordTipWindow_) {
        switch (e->type()) {
        case QEvent::Enter:
            if (wordGlobal_) pointerGlobal_ = wordGlobal_;
            hoverLeaveTimer_.stop();
            break;
        case QEvent::MouseMove:
            hoverLeaveTimer_.stop();
            break;
        case QEvent::Leave:
            hoverLeaveTimer_.start(220);
            break;
        case QEvent::PlatformSurface:
            if (static_cast<QPlatformSurfaceEvent*>(e)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated) {
                const auto hwnd = reinterpret_cast<HWND>(wordTipWindow_->winId());
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW);
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            }
            break;
        default: break;
        }
    }
    return QQuickView::eventFilter(watched, e);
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
