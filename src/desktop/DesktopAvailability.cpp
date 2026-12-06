#include "desktop/DesktopAvailability.h"
#include <wtsapi32.h>
using namespace myasr::desktop;
namespace {
std::optional<bool> currentDesktop() {
    LPWSTR data = nullptr;
    DWORD size{};
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE,WTS_CURRENT_SESSION,
                                     WTSSessionInfoEx,&data,&size)) return {};
    std::optional<bool> result;
    if (data && size >= sizeof(WTSINFOEXW)) {
        auto& info = *reinterpret_cast<WTSINFOEXW*>(data);
        if (info.Level == 1) {
            const auto& level = info.Data.WTSInfoExLevel1;
            if (level.SessionState != WTSActive || level.SessionFlags == WTS_SESSIONSTATE_LOCK)
                result = false;
            else if (level.SessionFlags == WTS_SESSIONSTATE_UNLOCK) result = true;
        }
    }
    WTSFreeMemory(data);
    return result;
}
}
DesktopAvailability::DesktopAvailability(std::function<void(SessionInput)> send, DesktopQuery query)
    : send_(std::move(send)), query_(query ? std::move(query) : currentDesktop) {
    retry_.setSingleShot(true);
    QObject::connect(&retry_, &QTimer::timeout, &retry_, [this]{ refresh(); });
}
DesktopAvailability::~DesktopAvailability() {
    if (registered_) WTSUnRegisterSessionNotification(hwnd_);
}
void DesktopAvailability::attach(HWND hwnd) {
    retry_.stop();
    if (registered_) WTSUnRegisterSessionNotification(hwnd_);
    registered_ = false;
    published_.reset();
    hwnd_ = hwnd;
    refresh();
}
void DesktopAvailability::refresh() {
    if (!hwnd_) return;
    if (!haveSession_) haveSession_ = ProcessIdToSessionId(GetCurrentProcessId(),&session_);
    if (!registered_) registered_ = WTSRegisterSessionNotification(hwnd_,NOTIFY_FOR_THIS_SESSION);
    auto state = (registered_ && haveSession_) ? query_() : std::nullopt;
    publish(state.value_or(false));
    if (state) retry_.stop();
    else retry_.start(1500);
}
void DesktopAvailability::unavailable() {
    retry_.stop();
    publish(false);
}
void DesktopAvailability::publish(bool available) {
    if (published_ == available) return;
    published_ = available;
    send_(DesktopAvailable{available});
}
void DesktopAvailability::sessionChange(WPARAM kind, DWORD session) {
    if (!haveSession_ || session != session_) return;
    switch (kind) {
    case WTS_SESSION_LOCK: case WTS_CONSOLE_DISCONNECT: case WTS_REMOTE_DISCONNECT:
    case WTS_SESSION_LOGOFF: unavailable(); break;
    case WTS_SESSION_UNLOCK: case WTS_CONSOLE_CONNECT: case WTS_REMOTE_CONNECT:
    case WTS_SESSION_DESKTOP_READY: refresh(); break;
    }
}
void DesktopAvailability::powerChange(WPARAM kind) {
    switch (kind) {
    case PBT_APMSUSPEND:
        retry_.stop();
        published_.reset();
        send_(Sleep{});
        break;
    case PBT_APMRESUMEAUTOMATIC:
        published_.reset();
        send_(Resume{}); // The controller invalidates its desktop state and requests a query.
        break;
    case PBT_APMRESUMESUSPEND:
        refresh(); // User activity can follow an already completed automatic wake.
        break;
    }
}
