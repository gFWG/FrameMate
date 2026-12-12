#include "ocr/GameCapture.h"
#include "ocr/WgcCapture.h"

#include <QBackingStore>
#include <QGuiApplication>
#include <QHash>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QTimer>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <dwmapi.h>
#include <windows.h>
#include <mutex>
#include <optional>
#include <vector>

namespace myasr::ocr {
namespace {
struct WindowIdentity {
    HWND hwnd{};
    DWORD pid{};
    FILETIME created{};
    QString title;
    QString className;
};
struct DpiScope {
    DPI_AWARENESS_CONTEXT previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ~DpiScope() { if (previous) SetThreadDpiAwarenessContext(previous); }
};
QRect winRect(const RECT& r) { return {r.left, r.top, r.right-r.left, r.bottom-r.top}; }
bool geometry(HWND hwnd, QRect& client, QRect& bounds) {
    DpiScope aware;
    RECT nativeClient{}, nativeWindow{};
    POINT topLeft{}, bottomRight{};
    if (!GetClientRect(hwnd, &nativeClient) || !GetWindowRect(hwnd, &nativeWindow)) return false;
    topLeft = {nativeClient.left, nativeClient.top};
    bottomRight = {nativeClient.right, nativeClient.bottom};
    if (!ClientToScreen(hwnd, &topLeft) || !ClientToScreen(hwnd, &bottomRight)) return false;
    client = QRect(topLeft.x, topLeft.y, bottomRight.x-topLeft.x, bottomRight.y-topLeft.y);
    bounds = winRect(nativeWindow);
    return client.width() > 0 && client.height() > 0 && !bounds.isEmpty();
}
bool sameFileTime(FILETIME a, FILETIME b) {
    return a.dwHighDateTime == b.dwHighDateTime && a.dwLowDateTime == b.dwLowDateTime;
}
bool identify(HWND hwnd, WindowIdentity& result) {
    if (!IsWindow(hwnd) || GetAncestor(hwnd, GA_ROOT) != hwnd) return false;
    DWORD pid{};
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId()) return false;
    const int length = std::min(GetWindowTextLengthW(hwnd), 1024);
    std::wstring title(static_cast<std::size_t>(length) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, title.data(), length + 1);
    title.resize(std::max(copied, 0));
    wchar_t className[256]{};
    if (!GetClassNameW(hwnd, className, 256)) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    FILETIME created{}, exit{}, kernel{}, user{};
    const BOOL okay = GetProcessTimes(process, &created, &exit, &kernel, &user);
    CloseHandle(process);
    if (!okay) return false;
    result = {hwnd, pid, created, QString::fromStdWString(title), QString::fromWCharArray(className)};
    return true;
}
bool sameWindow(const WindowIdentity& a, const WindowIdentity& b) {
    return a.hwnd == b.hwnd && a.pid == b.pid && sameFileTime(a.created, b.created) &&
           a.className == b.className;
}
bool oneMonitor(QRect rect) {
    RECT native{rect.left(), rect.top(), rect.left()+rect.width(), rect.top()+rect.height()};
    const HMONITOR monitor = MonitorFromRect(&native, MONITOR_DEFAULTTONULL);
    MONITORINFO info{sizeof(info)};
    return monitor && GetMonitorInfoW(monitor, &info) && winRect(info.rcMonitor).contains(rect);
}
bool obscured(HWND target, QRect area) {
    DpiScope aware;
    for (HWND above = GetTopWindow(nullptr); above && above != target; above = GetWindow(above, GW_HWNDNEXT)) {
        if (!IsWindowVisible(above) || IsIconic(above)) continue;
        DWORD pid{};
        GetWindowThreadProcessId(above, &pid);
        if (pid == GetCurrentProcessId()) continue;
        DWORD cloaked{};
        if (SUCCEEDED(DwmGetWindowAttribute(above, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) continue;
        RECT box{};
        if (SUCCEEDED(DwmGetWindowAttribute(above, DWMWA_EXTENDED_FRAME_BOUNDS, &box, sizeof(box))) &&
            winRect(box).intersects(area)) return true;
    }
    return false;
}

class SelectionWindow : public QWindow {
public:
    using Done = std::function<void(QRect)>;
    SelectionWindow(QRect physicalClient, Done done)
        : client_(physicalClient), done_(std::move(done)), backing_(this) {
        setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
        QSurfaceFormat format;
        format.setAlphaBufferSize(8);
        setFormat(format);
        setCursor(Qt::CrossCursor);
        resize(physicalClient.size());
        create();
        const auto hwnd = reinterpret_cast<HWND>(winId());
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW);
        show();
        SetWindowPos(hwnd, HWND_TOPMOST, physicalClient.x(), physicalClient.y(),
                     physicalClient.width(), physicalClient.height(), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    bool nativeEvent(const QByteArray& eventType, void* message, qintptr* result) override {
        const auto* event = static_cast<MSG*>(message);
        if (event->message == WM_MOUSEACTIVATE) { *result = MA_NOACTIVATE; return true; }
        return QWindow::nativeEvent(eventType, message, result);
    }
protected:
    bool event(QEvent* event) override {
        if (event->type() == QEvent::UpdateRequest) { paint(); return true; }
        return QWindow::event(event);
    }
    void exposeEvent(QExposeEvent*) override { if (isExposed()) paint(); }
    void resizeEvent(QResizeEvent*) override { backing_.resize(size()); requestUpdate(); }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::RightButton) { done_({}); return; }
        if (event->button() != Qt::LeftButton) return;
        POINT p{};
        if (GetCursorPos(&p)) { start_ = QPoint(p.x, p.y); end_ = start_; dragging_ = true; requestUpdate(); }
    }
    void mouseMoveEvent(QMouseEvent*) override {
        if (!dragging_) return;
        POINT p{};
        if (GetCursorPos(&p)) { end_ = QPoint(p.x, p.y); requestUpdate(); }
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (!dragging_ || event->button() != Qt::LeftButton) return;
        POINT p{};
        if (GetCursorPos(&p)) end_ = QPoint(p.x, p.y);
        dragging_ = false;
        const QRect selection = QRect(start_, end_).normalized().intersected(client_);
        done_(selection.width() >= 16 && selection.height() >= 16 ? selection : QRect{});
    }
private:
    void paint() {
        if (!isExposed()) return;
        backing_.resize(size());
        backing_.beginPaint(QRect(QPoint(), size()));
        QPaintDevice* surface = backing_.paintDevice();
        QPainter painter(surface);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(QRect(QPoint(), size()), QColor(0, 0, 0, 45));
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setPen(QPen(QColor(255, 255, 255), 2));
        if (dragging_) {
            const qreal scale = devicePixelRatio();
            const auto first = (start_ - client_.topLeft()) / scale;
            const auto last = (end_ - client_.topLeft()) / scale;
            painter.drawRect(QRect(first, last).normalized());
        }
        painter.end();
        backing_.endPaint();
        backing_.flush(QRect(QPoint(), size()));
    }
    QRect client_;
    Done done_;
    QBackingStore backing_;
    QPoint start_, end_;
    bool dragging_{};
};
}

struct GameCapture::Impl {
    explicit Impl(GameCapture& owner) : q(owner) {
        timer.setInterval(120);
        QObject::connect(&timer, &QTimer::timeout, &q, [this] { poll(); });
    }
    GameCapture& q;
    ~Impl() { unhook(); }
    static QHash<HWINEVENTHOOK, Impl*>& hooks() {
        static QHash<HWINEVENTHOOK, Impl*> active;
        return active;
    }
    static void CALLBACK onEvent(HWINEVENTHOOK hook, DWORD, HWND hwnd, LONG object, LONG child,
                                 DWORD, DWORD) {
        auto* self = hooks().value(hook, nullptr);
        if (!self || object != OBJID_WINDOW || child != CHILDID_SELF || !self->chosen ||
            self->chosen->hwnd != hwnd) return;
        const auto selection = self->selectionVersion;
        QTimer::singleShot(0, &self->q, [self, selection] {
            if (!self->chosen || self->selectionVersion != selection) return;
            self->clear();
            self->tell(QStringLiteral("目标窗口已关闭，请重新选择"));
        });
    }
    void unhook() {
        if (!destroyHook) return;
        hooks().remove(destroyHook);
        UnhookWinEvent(destroyHook);
        destroyHook = nullptr;
    }
    QTimer timer;
    HWINEVENTHOOK destroyHook{};
    std::vector<WindowIdentity> windows;
    std::optional<WindowIdentity> chosen;
    std::unique_ptr<WgcCapture> capture;
    std::unique_ptr<SelectionWindow> selector;
    QRect client, bounds, roi;
    QRect calibratedArea;
    QSize calibratedSize;
    bool enabled{}, hasCalibration{}, requesting{}, failed{};
    quint64 epoch{};
    quint64 geometryVersion{};
    quint64 selectionVersion{};
    QString message = QStringLiteral("请选择游戏窗口");
    struct Inbox {
        std::mutex mutex;
        bool queued{};
        QImage latest;
        quint64 epoch{};
        quint64 geometry{};
    };
    std::shared_ptr<Inbox> inbox = std::make_shared<Inbox>();

    void tell(QString text) {
        if (message == text) return;
        message = std::move(text);
        emit q.changed();
    }
    void stop() {
        ++epoch;
        if (capture) { capture->stop(); capture.reset(); emit q.changed(); }
        std::lock_guard lock(inbox->mutex);
        inbox->latest = {};
        inbox->epoch = epoch;
    }
    void clear() {
        stop();
        unhook();
        ++selectionVersion;
        selector.reset();
        chosen.reset();
        requesting = hasCalibration = failed = false;
        timer.stop();
        client = bounds = roi = {};
        tell(QStringLiteral("请选择游戏窗口"));
        emit q.changed();
    }
    void start() {
        if (capture || !chosen) return;
        const quint64 generation = ++epoch;
        QPointer<GameCapture> guarded(&q);
        auto shared = inbox;
        capture = std::make_unique<WgcCapture>(chosen->hwnd, roi, bounds, geometryVersion,
            [guarded, shared, generation](QImage image, std::uint64_t geometry) {
                {
                    std::lock_guard lock(shared->mutex);
                    shared->latest = std::move(image);
                    shared->epoch = generation;
                    shared->geometry = geometry;
                    if (shared->queued) return;
                    shared->queued = true;
                }
                if (!guarded) return;
                QMetaObject::invokeMethod(guarded, [guarded, shared] {
                    QImage image;
                    quint64 generation{};
                    quint64 geometry{};
                    {
                        std::lock_guard lock(shared->mutex);
                        image = std::move(shared->latest);
                        generation = shared->epoch;
                        geometry = shared->geometry;
                        shared->queued = false;
                    }
                    if (guarded && guarded->d->capture && guarded->d->epoch == generation &&
                        guarded->d->geometryVersion == geometry && !image.isNull())
                        emit guarded->frame(std::move(image));
                }, Qt::QueuedConnection);
            },
            [guarded, generation](QString error, bool targetClosed) {
                if (!guarded) return;
                QMetaObject::invokeMethod(guarded, [guarded, generation, targetClosed, error=std::move(error)] {
                    if (!guarded || guarded->d->epoch != generation) return;
                    if (targetClosed) {
                        guarded->d->clear();
                        guarded->d->tell(error);
                        return;
                    }
                    guarded->d->failed = true;
                    guarded->d->stop();
                    guarded->d->tell(error);
                }, Qt::QueuedConnection);
            });
        tell(QStringLiteral("正在识别游戏窗口"));
        emit q.changed();
    }
    void beginSelection() {
        if (!chosen || selector) return;
        const QRect selectionClient = client;
        const quint64 selection = ++selectionVersion;
        requesting = false;
        stop();
        if (!enabled || !chosen) return;
        selector = std::make_unique<SelectionWindow>(client, [this, selectionClient, selection](QRect selected) {
            QTimer::singleShot(0, &q, [this, selectionClient, selection, selected] {
                if (selection != selectionVersion || !enabled || !selector) return;
                selector.reset();
                QRect now, window;
                if (!chosen || !geometry(chosen->hwnd, now, window) || now != selectionClient ||
                    GetForegroundWindow() != chosen->hwnd) {
                    tell(QStringLiteral("窗口已变化，请重新框选"));
                    return;
                }
                if (selected.isEmpty()) {
                    tell(hasCalibration ? QStringLiteral("已取消框选") : QStringLiteral("请框选对白区域"));
                    poll();
                    return;
                }
                calibratedArea = selected.translated(-now.topLeft());
                calibratedSize = now.size();
                hasCalibration = true;
                failed = false;
                roi = selected;
                emit q.changed();
                poll();
            });
        });
        tell(QStringLiteral("拖动鼠标框选对白区域，右键取消"));
    }
    void poll() {
        if (!chosen) return;
        WindowIdentity current;
        if (!identify(chosen->hwnd, current) || !sameWindow(*chosen, current)) { clear(); return; }
        QRect newClient, newBounds;
        const bool okay = geometry(chosen->hwnd, newClient, newBounds);
        const bool foreground = GetForegroundWindow() == chosen->hwnd && !IsIconic(chosen->hwnd);
        if (!enabled || !okay || !foreground) {
            if (selector) { ++selectionVersion; selector.reset(); tell(QStringLiteral("框选已取消")); }
            stop();
            if (!enabled) tell(QStringLiteral("已暂停"));
            else if (requesting) tell(QStringLiteral("请切回目标窗口后框选"));
            else tell(QStringLiteral("等待目标窗口处于前台"));
            return;
        }
        if (selector) {
            if (client != newClient) { ++selectionVersion; selector.reset(); tell(QStringLiteral("窗口已变化，请重新框选")); }
            return;
        }
        client = newClient;
        bounds = newBounds;
        if (requesting) { beginSelection(); return; }
        if (!hasCalibration) {
            stop();
            if (!message.contains(QStringLiteral("重新框选"))) tell(QStringLiteral("请框选对白区域"));
            return;
        }
        const double oldRatio = double(calibratedSize.width()) / calibratedSize.height();
        const double newRatio = double(client.width()) / client.height();
        // DPI virtualization and integer client sizes can each round by a
        // physical pixel. Four pixels accommodates both edges after scaling.
        if (std::abs(oldRatio-newRatio) * client.height() > 4.0) {
            hasCalibration = false;
            roi = {};
            stop();
            tell(QStringLiteral("窗口比例已改变，请重新框选"));
            emit q.changed();
            return;
        }
        // Project the original half-open edges with exact ratios. Even at
        // 1:1, ceil((top + height) * scale) on normalized floats can add a row.
        const auto scale = [](int position, int from, int to, bool upper = false) {
            return int((qint64(position) * to + (upper ? from - 1 : 0)) / from);
        };
        const auto x = [&](int p, bool upper = false) {
            return client.x() + scale(p, calibratedSize.width(), client.width(), upper);
        };
        const auto y = [&](int p, bool upper = false) {
            return client.y() + scale(p, calibratedSize.height(), client.height(), upper);
        };
        const QRect next(QPoint(x(calibratedArea.left()), y(calibratedArea.top())),
                         QPoint(x(calibratedArea.right()+1,true)-1, y(calibratedArea.bottom()+1,true)-1));
        if (!client.contains(next) || !oneMonitor(next)) {
            stop();
            tell(QStringLiteral("识别区域跨屏或超出窗口，请调整窗口"));
            return;
        }
        if (obscured(chosen->hwnd, next)) {
            stop();
            tell(QStringLiteral("识别区域被其他窗口遮挡"));
            return;
        }
        if (roi != next) {
            const bool resized = roi.size() != next.size();
            roi = next;
            ++geometryVersion;
            if (resized) stop();
            else if (capture) capture->setCrop(roi, bounds, geometryVersion);
            emit q.changed();
        }
        if (!enabled || !chosen || !hasCalibration) return;
        if (failed) return;
        if (!capture) start();
        else capture->setCrop(roi, bounds, geometryVersion);
    }
};

GameCapture::GameCapture(QObject* parent) : QObject(parent), d(std::make_unique<Impl>(*this)) {}
GameCapture::~GameCapture() { d->stop(); }
QStringList GameCapture::refreshWindows() {
    d->windows.clear();
    EnumWindows([](HWND hwnd, LPARAM param) -> BOOL {
        auto* list = reinterpret_cast<std::vector<WindowIdentity>*>(param);
        WindowIdentity identity;
        DWORD cloaked{};
        QRect client, bounds;
        if (IsWindowVisible(hwnd) && !(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) &&
            (!SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || !cloaked) &&
            identify(hwnd, identity) && !identity.title.isEmpty() && geometry(hwnd, client, bounds))
            list->push_back(std::move(identity));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&d->windows));
    if (d->chosen) {
        WindowIdentity current;
        if (!identify(d->chosen->hwnd, current) || !sameWindow(*d->chosen, current)) {
            d->clear();
        } else if (std::none_of(d->windows.begin(), d->windows.end(), [this](const auto& item) {
                       return sameWindow(item, *d->chosen);
                   })) {
            d->windows.push_back(std::move(current));
        }
    }
    QStringList titles;
    for (const auto& window : d->windows)
        titles << QStringLiteral("%1  [PID %2]").arg(window.title).arg(window.pid);
    emit changed();
    return titles;
}
void GameCapture::select(int index) {
    d->clear();
    if (index < 0 || static_cast<std::size_t>(index) >= d->windows.size()) return;
    WindowIdentity current;
    if (!identify(d->windows[index].hwnd, current) || !sameWindow(d->windows[index], current)) {
        d->tell(QStringLiteral("窗口已关闭，请重新选择"));
        return;
    }
    d->chosen = current;
    d->timer.start();
    d->destroyHook = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_DESTROY, nullptr,
        &Impl::onEvent, current.pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (d->destroyHook) Impl::hooks().insert(d->destroyHook, d.get());
    d->tell(QStringLiteral("请框选对白区域"));
    emit changed();
}
void GameCapture::calibrate() {
    if (!d->chosen) { d->tell(QStringLiteral("请选择游戏窗口")); return; }
    if (!d->enabled) { d->tell(QStringLiteral("请先启用窗口识别")); return; }
    d->failed = false;
    ++d->selectionVersion;
    d->selector.reset();
    d->requesting = true;
    d->stop();
    d->tell(QStringLiteral("请切回目标窗口后框选"));
    d->poll();
}
void GameCapture::setEnabled(bool enabled) {
    if (d->enabled == enabled) return;
    d->enabled = enabled;
    d->failed = false;
    if (!enabled) { d->requesting = false; ++d->selectionVersion; d->selector.reset(); d->stop(); }
    d->poll();
    emit changed();
}
void GameCapture::clear() { d->clear(); }
int GameCapture::selected() const {
    if (!d->chosen) return -1;
    const auto it = std::find_if(d->windows.begin(), d->windows.end(), [this](const auto& item) {
        return sameWindow(item, *d->chosen);
    });
    return it == d->windows.end() ? -1 : int(it - d->windows.begin());
}
bool GameCapture::calibrated() const { return d->hasCalibration; }
QString GameCapture::status() const { return d->message; }
bool GameCapture::running() const { return bool(d->capture); }
QRect GameCapture::screenRect() const { return d->roi; }
}
