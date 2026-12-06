#pragma once
#include "desktop/AppComposition.h"
#include <QTimer>
#include <windows.h>
namespace myasr::desktop {
class DesktopAvailability {
public:
    DesktopAvailability(std::function<void(core::SessionInput)>, DesktopQuery);
    ~DesktopAvailability();
    void attach(HWND);
    void refresh();
    void sessionChange(WPARAM kind, DWORD session);
    void powerChange(WPARAM kind);
private:
    void unavailable();
    void publish(bool available);
    std::function<void(core::SessionInput)> send_;
    DesktopQuery query_;
    QTimer retry_;
    std::optional<bool> published_;
    HWND hwnd_{};
    DWORD session_{};
    bool registered_{}, haveSession_{};
};
}
