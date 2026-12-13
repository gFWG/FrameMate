#include "desktop/TrayIcon.h"
#include "desktop/OcrController.h"
#include <QGuiApplication>
#include <QIcon>
#include <windowsx.h>
#include <strsafe.h>
using namespace myasr::desktop;
namespace {
constexpr UINT callbackMessage = WM_APP + 1;
constexpr wchar_t className[] = L"MyASR.TrayWindow";
}
TrayIcon::TrayIcon(DesktopViewModel& model,std::function<void(SessionInput)> send,DesktopQuery query)
    : model_(model), desktop_(std::move(send), std::move(query)) {
    retry_.setSingleShot(true);
    QObject::connect(&retry_,&QTimer::timeout,&retry_,[this]{ addIcon(); });
}
TrayIcon::~TrayIcon() {
    shutdown();
    if (icon_) DestroyIcon(icon_);
}
void TrayIcon::shutdown() {
    retry_.stop();
    if (hwnd_) {
        Shell_NotifyIconW(NIM_DELETE,&data_);
        // The WTS subscription must be released before destroying its window.
        desktop_.attach(nullptr);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}
bool TrayIcon::initialize() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = procedure;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = className;
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW,className,L"MyASR",WS_POPUP,
                            0,0,0,0,nullptr,nullptr,wc.hInstance,this);
    if (!hwnd_) return false;
    const auto size = QSize(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
    icon_ = QGuiApplication::windowIcon().pixmap(size).toImage().toHICON();
    data_.cbSize = sizeof(data_);
    data_.hWnd = hwnd_;
    data_.uID = 1;
    data_.uFlags = NIF_ICON|NIF_MESSAGE|NIF_TIP|NIF_SHOWTIP;
    data_.hIcon = icon_;
    data_.uCallbackMessage = callbackMessage;
    addIcon();
    desktop_.attach(hwnd_);
    return true;
}
void TrayIcon::addIcon() {
    if (Shell_NotifyIconW(NIM_ADD,&data_)) {
        data_.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION,&data_);
        retry_.stop();
    } else retry_.start(2000);
}
void TrayIcon::refresh() {
    if (!hwnd_) return;
    const auto status=ocr_ && ocr_->ocrMode() ? "OCR · "+ocr_->status() : model_.view().value("status").toString();
    auto tip = (QStringLiteral("FrameMate · ")+status).toStdWString();
    if (tip == data_.szTip) return;
    StringCchCopyNW(data_.szTip,ARRAYSIZE(data_.szTip),tip.c_str(),ARRAYSIZE(data_.szTip)-1);
    Shell_NotifyIconW(NIM_MODIFY,&data_);
}
void TrayIcon::reportWorkbenchFailure() {
    if (!hwnd_) return;
    auto notification = data_;
    notification.uFlags = NIF_INFO;
    notification.dwInfoFlags = NIIF_WARNING;
    StringCchCopyW(notification.szInfoTitle, ARRAYSIZE(notification.szInfoTitle), L"FrameMate 工作台加载失败");
    StringCchCopyW(notification.szInfo, ARRAYSIZE(notification.szInfo),
                   L"请检查发布目录是否完整，然后重新打开工作台。");
    Shell_NotifyIconW(NIM_MODIFY, &notification);
}
void TrayIcon::menu(std::optional<POINT> anchor) {
    auto view = model_.view();
    HMENU popup = CreatePopupMenu();
    if (!popup) return;
    auto entry = [&](UINT id,const wchar_t* label,bool enabled=true) {
        AppendMenuW(popup, MF_STRING|(enabled ? MF_ENABLED : MF_GRAYED),id,label);
    };
    const bool ocrMode=ocr_ && ocr_->ocrMode();
    if (ocrMode) {
        entry(0,ocr_->status().toStdWString().c_str(),false);
        AppendMenuW(popup,MF_SEPARATOR,0,nullptr);
        entry(DesktopViewModel::ToggleVisible,ocr_->paused()?L"继续识别":L"暂停识别",ocr_->calibrated());
    } else {
        entry(0,view.value("status").toString().toStdWString().c_str(),false);
        AppendMenuW(popup,MF_SEPARATOR,0,nullptr);
        entry(DesktopViewModel::Previous,L"上一句",view.value("previous").toBool());
        entry(DesktopViewModel::Next,L"下一句",view.value("next").toBool());
        entry(DesktopViewModel::Live,L"回到实时",view.value("live").toBool());
        AppendMenuW(popup,MF_SEPARATOR,0,nullptr);
        entry(DesktopViewModel::ToggleVisible,view.value("visible").toBool()?L"隐藏浮窗":L"显示浮窗");
    }
    entry(DesktopViewModel::Settings,L"打开工作台");
    entry(DesktopViewModel::Quit,L"退出");
    POINT point = anchor.value_or(POINT{});
    if (!anchor) {
        NOTIFYICONIDENTIFIER id{sizeof(id),hwnd_,data_.uID};
        RECT rect{};
        if (SUCCEEDED(Shell_NotifyIconGetRect(&id,&rect))) point = {rect.left,rect.top};
        else GetCursorPos(&point);
    }
    SetForegroundWindow(hwnd_);
    int cmd = TrackPopupMenu(popup,TPM_RETURNCMD|TPM_RIGHTBUTTON,point.x,point.y,0,hwnd_,nullptr);
    PostMessageW(hwnd_,WM_NULL,0,0);
    DestroyMenu(popup);
    if (cmd) model_.command(cmd);
    if (cmd != DesktopViewModel::Settings && cmd != DesktopViewModel::Quit)
        Shell_NotifyIconW(NIM_SETFOCUS,&data_);
}
LRESULT CALLBACK TrayIcon::procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    auto* self = reinterpret_cast<TrayIcon*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<TrayIcon*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd,msg,wp,lp);
    if (self->taskbarCreated_ && msg == self->taskbarCreated_) { self->addIcon(); return 0; }
    switch (msg) {
    case callbackMessage:
        if (LOWORD(lp)==WM_CONTEXTMENU)
            self->menu(); // Version 4 supplies no coordinates for this notification.
        else if (LOWORD(lp)==NIN_KEYSELECT || LOWORD(lp)==NIN_SELECT)
            self->menu(POINT{GET_X_LPARAM(wp),GET_Y_LPARAM(wp)});
        return 0;
    case WM_WTSSESSION_CHANGE: self->desktop_.sessionChange(wp,DWORD(lp)); return 0;
    case WM_POWERBROADCAST: self->desktop_.powerChange(wp); return TRUE;
    case WM_ENDSESSION: if (wp) self->model_.command(DesktopViewModel::Quit); return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
