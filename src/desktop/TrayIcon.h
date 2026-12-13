#pragma once
#include "desktop/DesktopAvailability.h"
#include "desktop/DesktopViewModel.h"
#include <shellapi.h>
namespace myasr::desktop {
class OcrController;
class TrayIcon {
public:
    TrayIcon(DesktopViewModel&,std::function<void(core::SessionInput)>,DesktopQuery);
    ~TrayIcon();
    bool initialize();
    void shutdown();
    void refresh();
    void reportWorkbenchFailure();
    void setOcr(OcrController* ocr) { ocr_=ocr; }
    void checkDesktop() { desktop_.refresh(); }
private:
    static LRESULT CALLBACK procedure(HWND,UINT,WPARAM,LPARAM);
    void addIcon();
    void menu(std::optional<POINT> anchor = std::nullopt);
    DesktopViewModel& model_;
    OcrController* ocr_{};
    HWND hwnd_{};
    HICON icon_{};
    UINT taskbarCreated_{};
    NOTIFYICONDATAW data_{};
    QTimer retry_;
    DesktopAvailability desktop_;
};
}
