#include "desktop/AppRuntime.h"
#include "desktop/PackageCheck.h"
#include <QDir>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <optional>
#include <windows.h>

int main(int argc,char** argv) {
    QGuiApplication gui(argc,argv);
    gui.setApplicationName("MyASR"); // Keep the existing AppLocalDataLocation.
    gui.setApplicationDisplayName("FrameMate");
    const auto arguments = gui.arguments();
    const bool check = arguments.value(1) == "--verify-package";
    std::optional<QTemporaryDir> profile;
    if (check) {
        if (arguments.size() != 3 || (arguments[2] != "software" && arguments[2] != "d3d11")) return 2;
        profile.emplace();
        if (!profile->isValid()) return 3;
    }
    QDir data(check ? profile->path() : QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    data.mkpath(".");
    auto path = QDir::toNativeSeparators(data.filePath("instance.lock")).toStdWString();
    // OPEN_EXISTING needs no directory write privilege. Only create on first use.
    HANDLE lock = CreateFileW(path.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (lock == INVALID_HANDLE_VALUE && GetLastError()==ERROR_FILE_NOT_FOUND)
        lock = CreateFileW(path.c_str(),GENERIC_READ,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    const DWORD error = lock == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    if (error == ERROR_SHARING_VIOLATION) {
        MessageBoxW(nullptr,L"FrameMate 已在运行。",L"FrameMate",MB_OK|MB_ICONINFORMATION);
        return 0;
    }
    auto release = qScopeGuard([&]{ if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock); });
    if (error) {
        const auto message = QStringLiteral("无法打开应用锁（Windows 错误 %1）。请检查目录权限：\n%2")
            .arg(error).arg(data.absolutePath()).toStdWString();
        MessageBoxW(nullptr,message.c_str(),L"FrameMate",MB_OK|MB_ICONWARNING);
    }
    myasr::desktop::AppRuntime runtime(data.absolutePath(),!error,myasr::net::makeWinHttpTransport());
    // The windows have closed and all owners have returned. End the host's event loop.
    QObject::connect(&runtime.app(), &myasr::desktop::AppComposition::shutdownFinished,
                     &gui, []{ QCoreApplication::exit(0); }, Qt::QueuedConnection);
    if (check) {
        if (error) return 4;
        const int result = myasr::desktop::checkPackage(runtime, arguments[2] == "software");
        if (result) return result;
    } else if (!runtime.start()) return 1;
    return gui.exec();
}
