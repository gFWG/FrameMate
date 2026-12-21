#include "ocr/GameCapture.h"
#include "ocr/WgcCapture.h"

#include <QBackingStore>
#include <QGuiApplication>
#include <QHash>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QStyleHints>
#include <QTimer>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <dwmapi.h>
#include <windows.h>
#include <mutex>
#include <optional>
#include <functional>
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

// The same eligibility rules are used for hover and selection. Enumerating in
// z-order lets the picker respect overlapping windows without forwarding a
// click to the application underneath it.
std::vector<WindowIdentity> availableWindows() {
    std::vector<WindowIdentity> windows;
    EnumWindows([](HWND hwnd, LPARAM param) -> BOOL {
        auto* list = reinterpret_cast<std::vector<WindowIdentity>*>(param);
        WindowIdentity identity;
        DWORD cloaked{};
        QRect client, bounds;
        if (IsWindowVisible(hwnd) && !IsIconic(hwnd) && IsWindowEnabled(hwnd) &&
            !(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) &&
            (!SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || !cloaked) &&
            identify(hwnd, identity) && !identity.title.isEmpty() && geometry(hwnd, client, bounds))
            list->push_back(std::move(identity));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&windows));
    return windows;
}

struct PickerPalette {
    QColor background, ink, accent;
};

PickerPalette pickerPalette() {
    const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    return {QColor(dark ? "#201c20" : "#fff8f0"), QColor(dark ? "#fff4ec" : "#39292e"),
            QColor(dark ? "#ff979b" : "#ff7f83")};
}

void drawSelectionBorder(QPainter& painter, const QRectF& bounds, const QColor& accent) {
    // Keep the coral edge visible against arbitrary pixels in the target window.
    painter.setPen(QPen(QColor("#39292e"), 4));
    painter.drawRect(bounds);
    painter.setPen(QPen(accent, 2));
    painter.drawRect(bounds);
}

class PickerWindow final : public QWindow {
public:
    using Click = std::function<void(bool)>;
    PickerWindow(QScreen* screen, QRect physical, Click click)
        : QWindow(screen), physical_(physical), click_(std::move(click)), backing_(this) {
        DpiScope aware;
        setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        QSurfaceFormat format;
        format.setAlphaBufferSize(8);
        setFormat(format);
        setCursor(Qt::PointingHandCursor);
        // Give Qt its logical screen geometry before creating the HWND.
        // Otherwise Qt may apply its default 160x160 size after the native
        // physical positioning below, especially on the primary high-DPI screen.
        setGeometry(screen->geometry());
        create();
        const HWND hwnd = reinterpret_cast<HWND>(winId());
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_TOOLWINDOW);
        show();
        SetWindowPos(hwnd, HWND_TOPMOST, physical.x(), physical.y(), physical.width(),
                     physical.height(), SWP_SHOWWINDOW);
        requestActivate();
    }
    bool coversMonitor() const {
        DpiScope aware;
        RECT native{};
        const bool okay = GetWindowRect(reinterpret_cast<HWND>(winId()), &native) &&
                          winRect(native).contains(physical_);
        if (!okay) qWarning() << "picker geometry" << winRect(native) << physical_ << geometry();
        return okay;
    }
    void setHighlight(QRect rect, const QString& title) {
        if (highlight_ == rect && title_ == title) return;
        highlight_ = rect;
        title_ = title;
        requestUpdate();
    }
protected:
    bool event(QEvent* event) override {
        if (event->type() == QEvent::UpdateRequest) { paint(); return true; }
        return QWindow::event(event);
    }
    void exposeEvent(QExposeEvent*) override { if (isExposed()) paint(); }
    void resizeEvent(QResizeEvent*) override { backing_.resize(size()); requestUpdate(); }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::RightButton) click_(false);
        else if (event->button() == Qt::LeftButton) pressed_ = true;
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && pressed_) { pressed_ = false; click_(true); }
    }
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Escape) click_(false);
    }
private:
    void paint() {
        if (!isExposed()) return;
        backing_.resize(size());
        backing_.beginPaint(QRect(QPoint(), size()));
        QPainter painter(backing_.paintDevice());
        const auto theme = pickerPalette();
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(QRect(QPoint(), size()), QColor(57, 41, 46, 65));
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        if (!highlight_.isEmpty()) {
            const auto dpr = devicePixelRatio();
            const QRectF box((highlight_.x() - physical_.x()) / dpr,
                             (highlight_.y() - physical_.y()) / dpr,
                             highlight_.width() / dpr, highlight_.height() / dpr);
            // Keep a nonzero alpha over the target. Fully transparent pixels
            // on a layered Win32 window are skipped by native hit testing,
            // which would leak the selecting click to the game.
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            painter.fillRect(box, QColor(57, 41, 46, 30));
            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
            drawSelectionBorder(painter, box.adjusted(2, 2, -2, -2), theme.accent);
        }
        painter.fillRect(QRect(0, 0, width(), 44), theme.background);
        painter.fillRect(QRect(0, 42, width(), 2), theme.accent);
        painter.setPen(theme.ink);
        painter.drawText(QRect(16, 0, width() - 32, 44), Qt::AlignVCenter | Qt::AlignLeft,
                         title_.isEmpty() ? QStringLiteral("点击目标窗口    Esc 取消") :
                         QStringLiteral("点击选择  %1    Esc 取消").arg(title_));
        painter.end();
        backing_.endPaint();
        backing_.flush(QRect(QPoint(), size()));
    }
    QRect physical_, highlight_;
    QString title_;
    Click click_;
    QBackingStore backing_;
    bool pressed_{};
};

QScreen* selectionScreen(QRect client) {
    RECT rect{client.x(), client.y(), client.x() + client.width(), client.y() + client.height()};
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST), &info)) {
        // On Windows Qt scales screen sizes but preserves native screen origins.
        for (auto* screen : QGuiApplication::screens()) {
            if (screen->geometry().topLeft() == winRect(info.rcMonitor).topLeft()) return screen;
        }
    }
    return QGuiApplication::primaryScreen();
}

class SelectionWindow : public QWindow {
public:
    using Done = std::function<void(QRect)>;
    SelectionWindow(QRect physicalClient, Done done)
        : QWindow(selectionScreen(physicalClient)), client_(physicalClient),
          done_(std::move(done)), backing_(this) {
        setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
        QSurfaceFormat format;
        format.setAlphaBufferSize(8);
        setFormat(format);
        setCursor(Qt::CrossCursor);
        // Create on the target screen in Qt logical units. Creating on the
        // primary screen first can let a deferred DPI change undo SetWindowPos.
        const auto origin = screen()->geometry().topLeft();
        const auto dpr = screen()->devicePixelRatio();
        setGeometry(QRect(origin + (physicalClient.topLeft() - origin) / dpr, physicalClient.size() / dpr));
        create();
        const auto hwnd = reinterpret_cast<HWND>(winId());
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW);
        show();
        SetWindowPos(hwnd, HWND_TOPMOST, physicalClient.x(), physicalClient.y(),
                     physicalClient.width(), physicalClient.height(), SWP_NOACTIVATE | SWP_SHOWWINDOW);
        activeSelector() = this;
        keyboardHook_ = SetWindowsHookExW(WH_KEYBOARD_LL, &SelectionWindow::keyboard, GetModuleHandleW(nullptr), 0);
    }
    ~SelectionWindow() override {
        if (activeSelector() == this) activeSelector() = nullptr;
        if (keyboardHook_) UnhookWindowsHookEx(keyboardHook_);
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
    static SelectionWindow*& activeSelector() {
        static SelectionWindow* selector{};
        return selector;
    }
    static LRESULT CALLBACK keyboard(int code, WPARAM message, LPARAM data) {
        if (code == HC_ACTION && activeSelector()) {
            const auto* key = reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
            if (key->vkCode == VK_ESCAPE) {
                if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) {
                    QPointer<SelectionWindow> selector(activeSelector());
                    QTimer::singleShot(0, activeSelector(), [selector] {
                        if (selector) selector->done_({});
                    });
                }
                return 1;
            }
        }
        return CallNextHookEx(nullptr, code, message, data);
    }
    void paint() {
        if (!isExposed()) return;
        backing_.resize(size());
        backing_.beginPaint(QRect(QPoint(), size()));
        QPaintDevice* surface = backing_.paintDevice();
        QPainter painter(surface);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(QRect(QPoint(), size()), QColor(0, 0, 0, 45));
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        if (dragging_) {
            const qreal scale = devicePixelRatio();
            const auto first = (start_ - client_.topLeft()) / scale;
            const auto last = (end_ - client_.topLeft()) / scale;
            drawSelectionBorder(painter, QRect(first, last).normalized(), pickerPalette().accent);
        }
        painter.end();
        backing_.endPaint();
        backing_.flush(QRect(QPoint(), size()));
    }
    QRect client_;
    Done done_;
    QBackingStore backing_;
    HHOOK keyboardHook_{};
    QPoint start_, end_;
    bool dragging_{};
};
}

struct GameCapture::Impl {
    explicit Impl(GameCapture& owner) : q(owner) {
        timer.setInterval(120);
        QObject::connect(&timer, &QTimer::timeout, &q, [this] { poll(); });
        pickerTimer.setInterval(70);
        QObject::connect(&pickerTimer, &QTimer::timeout, &q, [this] { updatePicker(); });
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
    QTimer pickerTimer;
    HWINEVENTHOOK destroyHook{};
    std::vector<WindowIdentity> windows;
    std::optional<WindowIdentity> chosen;
    std::unique_ptr<WgcCapture> capture;
    std::unique_ptr<SelectionWindow> selector;
    std::vector<std::unique_ptr<PickerWindow>> pickers;
    std::optional<WindowIdentity> hovered;
    QRect client, bounds, roi;
    // Keep the original client-relative selection even when there is no
    // usable screen ROI at the current aspect ratio.
    QRect calibratedArea;
    QSize calibratedSize;
    QSize observedClientSize;
    UINT observedDpi{};
    qreal observedScreenScale{};
    bool enabled{}, requesting{}, failed{};
    quint64 epoch{};
    quint64 geometryVersion{};
    quint64 selectionVersion{};
    quint64 calibrationRevision{};
    QString message = QStringLiteral("请选择游戏窗口");
    struct Inbox {
        std::mutex mutex;
        bool queued{};
        QImage latest;
        quint64 epoch{};
        quint64 geometry{};
    };
    std::shared_ptr<Inbox> inbox = std::make_shared<Inbox>();

    void updatePicker() {
        if (pickers.empty()) return;
        hovered.reset();
        if (std::any_of(pickers.begin(), pickers.end(), [](const auto& window) {
                return !window->coversMonitor();
            })) {
            // A display change, failed positioning, or DPI transition must
            // never leave a partly uncovered chooser accepting game input.
            QTimer::singleShot(0, &q, [this] { endPicker(false); });
            return;
        }
        POINT cursor{};
        if (!GetCursorPos(&cursor)) return;
        QRect highlight;
        std::vector<HWND> zOrder;
        EnumWindows([](HWND hwnd, LPARAM data) -> BOOL {
            reinterpret_cast<std::vector<HWND>*>(data)->push_back(hwnd);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&zOrder));
        for (HWND hwnd : zOrder) {
            DWORD pid{}, cloaked{};
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == GetCurrentProcessId() || !IsWindowVisible(hwnd) || IsIconic(hwnd) ||
                (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT) ||
                (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked))
                continue;
            RECT nativeBounds{};
            if (!GetWindowRect(hwnd, &nativeBounds)) continue;
            const QRect candidateBounds = winRect(nativeBounds);
            if (!candidateBounds.contains(cursor.x, cursor.y)) continue;
            // Do not select a window through another window at a transparent
            // corner. Respect an explicitly defined native window region.
            HRGN region = CreateRectRgn(0, 0, 0, 0);
            const int kind = region ? GetWindowRgn(hwnd, region) : ERROR;
            const bool inside = kind == ERROR || PtInRegion(region,
                cursor.x - candidateBounds.x(), cursor.y - candidateBounds.y());
            if (region) DeleteObject(region);
            if (!inside) continue;
            // An ineligible window still occludes windows underneath it.
            WindowIdentity candidate;
            QRect candidateClient, windowBounds;
            if (!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) &&
                IsWindowEnabled(hwnd) && hwnd != GetShellWindow() &&
                identify(hwnd, candidate) && !candidate.title.isEmpty() &&
                geometry(hwnd, candidateClient, windowBounds)) {
                hovered = candidate;
                highlight = windowBounds;
            }
            break;
        }
        for (const auto& picker : pickers)
            picker->setHighlight(highlight, hovered ? hovered->title : QString{});
    }
    void endPicker(bool accept) {
        if (pickers.empty()) return;
        if (accept) updatePicker();
        const auto target = hovered;
        pickerTimer.stop();
        pickers.clear();
        hovered.reset();
        if (!accept || !target) {
            emit q.changed();
            emit q.pickingFinished(false);
            poll();
            return;
        }
        // Refresh and check the process identity again after the user's click.
        // This prevents an HWND recycled during selection from being captured.
        q.refreshWindows();
        const auto found = std::find_if(windows.begin(), windows.end(), [&](const auto& item) {
            return sameWindow(item, *target);
        });
        if (found == windows.end()) {
            tell(QStringLiteral("窗口已关闭，请重新选择"));
            emit q.pickingFinished(false);
            return;
        }
        q.select(int(found - windows.begin()));
        if (!chosen) { emit q.pickingFinished(false); return; }
        SetForegroundWindow(chosen->hwnd);
        q.calibrate();
        emit q.changed();
        emit q.pickingFinished(true);
    }
    void startPicker() {
        if (!pickers.empty()) return;
        // Suspend recognition without losing the prior region in case the
        // chooser is cancelled.
        stop();
        const auto screens = QGuiApplication::screens();
        struct Monitor { QRect rect; QString name; };
        std::vector<Monitor> monitors;
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (GetMonitorInfoW(monitor, reinterpret_cast<MONITORINFO*>(&info)))
                reinterpret_cast<std::vector<Monitor>*>(data)->push_back(
                    {winRect(info.rcMonitor), QString::fromWCharArray(info.szDevice)});
            return TRUE;
        }, reinterpret_cast<LPARAM>(&monitors));
        for (const auto& monitor : monitors) {
            auto it = std::find_if(screens.begin(), screens.end(), [&](QScreen* screen) {
                return screen->name().compare(monitor.name, Qt::CaseInsensitive) == 0 ||
                       screen->geometry().topLeft() == monitor.rect.topLeft();
            });
            QScreen* screen = it == screens.end() ? QGuiApplication::primaryScreen() : *it;
            if (!screen) continue;
            pickers.push_back(std::make_unique<PickerWindow>(screen, monitor.rect, [this](bool accept) {
                QTimer::singleShot(0, &q, [this, accept] { endPicker(accept); });
            }));
        }
        if (pickers.empty()) {
            tell(QStringLiteral("无法打开窗口选择"));
            emit q.pickingFinished(false);
            return;
        }
        pickerTimer.start();
        updatePicker();
        emit q.changed();
    }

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
        requesting = failed = false;
        timer.stop();
        client = bounds = roi = calibratedArea = {};
        calibratedSize = {};
        observedClientSize = {};
        observedDpi = 0;
        observedScreenScale = 0;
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
                    tell(q.calibrated() ? QStringLiteral("已取消框选") : QStringLiteral("请框选对白区域"));
                    if (!q.calibrated()) emit q.initialSelectionCancelled();
                    poll();
                    return;
                }
                calibratedArea = selected.translated(-now.topLeft());
                calibratedSize = now.size();
                observedClientSize = calibratedSize;
                observedDpi = GetDpiForWindow(chosen->hwnd);
                if (const auto* display = selectionScreen(selected)) observedScreenScale = display->devicePixelRatio();
                ++calibrationRevision;
                failed = false;
                roi = selected;
                emit q.changed();
                poll();
            });
        });
        tell(QStringLiteral("拖动鼠标框选对白区域，右键取消"));
    }
    void poll() {
        if (!pickers.empty()) return;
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
        if (calibratedSize.isEmpty()) {
            stop();
            if (!message.contains(QStringLiteral("重新框选"))) tell(QStringLiteral("请框选对白区域"));
            return;
        }
        const double oldRatio = double(calibratedSize.width()) / calibratedSize.height();
        const double newRatio = double(client.width()) / client.height();
        // DPI virtualization and integer client sizes can each round by a
        // physical pixel. Four pixels accommodates both edges after scaling.
        if (std::abs(oldRatio-newRatio) * client.height() > 4.0) {
            // A game can briefly fill the monitor before restoring its own
            // aspect ratio. Stop immediately, but retain the original selection
            // so recovery never depends on the duration of the transition.
            if (!roi.isEmpty()) {
                roi = {};
                stop();
                tell(QStringLiteral("等待窗口尺寸稳定"));
            } else {
                tell(QStringLiteral("窗口比例已改变，请重新框选"));
            }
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
        // DPI-unaware games can report a constant window DPI across monitors.
        const auto dpi = GetDpiForWindow(chosen->hwnd);
        const auto* display = selectionScreen(next);
        const auto scaleFactor = display ? display->devicePixelRatio() : observedScreenScale;
        const bool recalibrate = observedClientSize != client.size() || (dpi && dpi != observedDpi) ||
                                 scaleFactor != observedScreenScale;
        observedClientSize = client.size();
        if (dpi) observedDpi = dpi;
        observedScreenScale = scaleFactor;
        if (roi != next || recalibrate) {
            const bool resized = roi.size() != next.size();
            roi = next;
            if (recalibrate) ++calibrationRevision;
            ++geometryVersion;
            if (resized) stop();
            else if (capture) capture->setCrop(roi, bounds, geometryVersion);
            emit q.changed();
        }
        if (!enabled || !chosen || roi.isEmpty()) return;
        if (failed) return;
        if (!capture) start();
        else capture->setCrop(roi, bounds, geometryVersion);
    }
};

GameCapture::GameCapture(QObject* parent) : QObject(parent), d(std::make_unique<Impl>(*this)) {}
GameCapture::~GameCapture() { d->stop(); }
void GameCapture::recoverCapture() {
    if (!d->enabled || !d->chosen || d->roi.isEmpty()) return;
    if (d->capture) d->stop();
    d->failed = false;
    d->poll();
}

QStringList GameCapture::refreshWindows() {
    d->windows = availableWindows();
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
void GameCapture::startPicking() {
    if (!d->enabled) {
        d->tell(QStringLiteral("请先启用窗口识别"));
        emit pickingFinished(false);
        return;
    }
    d->startPicker();
}
void GameCapture::cancelPicking() { d->endPicker(false); }
bool GameCapture::picking() const { return !d->pickers.empty(); }
QString GameCapture::targetTitle() const { return d->chosen ? d->chosen->title : QString{}; }
void GameCapture::returnToTarget() {
    if (!d->chosen) return;
    WindowIdentity current;
    if (!identify(d->chosen->hwnd, current) || !sameWindow(*d->chosen, current)) {
        d->clear();
        return;
    }
    if (IsIconic(current.hwnd)) ShowWindow(current.hwnd, SW_RESTORE);
    if (!SetForegroundWindow(current.hwnd))
        d->tell(QStringLiteral("请切回目标窗口"));
}
void GameCapture::select(int index) {
    const auto previous = d->chosen;
    d->clear();
    if (index < 0 || static_cast<std::size_t>(index) >= d->windows.size()) return;
    WindowIdentity current;
    if (!identify(d->windows[index].hwnd, current) || !sameWindow(d->windows[index], current)) {
        d->tell(QStringLiteral("窗口已关闭，请重新选择"));
        return;
    }
    d->chosen = current;
    if (!previous || !sameWindow(*previous, current)) ++d->calibrationRevision;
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
    if (!enabled) {
        d->endPicker(false);
        d->requesting = false; ++d->selectionVersion; d->selector.reset(); d->stop();
    }
    d->poll();
    emit changed();
}
void GameCapture::clear() { d->endPicker(false); d->clear(); }
int GameCapture::selected() const {
    if (!d->chosen) return -1;
    const auto it = std::find_if(d->windows.begin(), d->windows.end(), [this](const auto& item) {
        return sameWindow(item, *d->chosen);
    });
    return it == d->windows.end() ? -1 : int(it - d->windows.begin());
}
bool GameCapture::calibrated() const { return !d->roi.isEmpty(); }
QString GameCapture::status() const { return d->message; }
bool GameCapture::running() const { return bool(d->capture); }
QRect GameCapture::screenRect() const { return d->roi; }
quint64 GameCapture::calibrationRevision() const { return d->calibrationRevision; }
}
