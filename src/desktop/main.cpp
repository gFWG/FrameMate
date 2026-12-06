#include "desktop/AppComposition.h"
#include "resources/SettingsStore.h"
#include "resources/ModelStore.h"
#include <QDir>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QScopeGuard>
#include <windows.h>

int main(int argc,char** argv) {
    QGuiApplication gui(argc,argv);
    gui.setApplicationName("MyASR");
    QDir data(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    data.mkpath(".");
    auto path = QDir::toNativeSeparators(data.filePath("instance.lock")).toStdWString();
    // OPEN_EXISTING needs no directory write privilege. Only create on first use.
    HANDLE lock = CreateFileW(path.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (lock == INVALID_HANDLE_VALUE && GetLastError()==ERROR_FILE_NOT_FOUND)
        lock = CreateFileW(path.c_str(),GENERIC_READ,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    const DWORD error = lock == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    if (error == ERROR_SHARING_VIOLATION) {
        MessageBoxW(nullptr,L"MyASR 已在运行。",L"MyASR",MB_OK|MB_ICONINFORMATION);
        return 0;
    }
    auto release = qScopeGuard([&]{ if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock); });
    if (error) {
        const auto message = QStringLiteral("无法打开应用锁（Windows 错误 %1）。请检查目录权限：\n%2")
            .arg(error).arg(data.absolutePath()).toStdWString();
        MessageBoxW(nullptr,message.c_str(),L"MyASR",MB_OK|MB_ICONWARNING);
    }
    myasr::desktop::AppComposition app;
    auto transport=myasr::net::makeWinHttpTransport();
    using namespace myasr::resources;
    std::unique_ptr<ModelStore> models;
    if(!error) models=std::make_unique<ModelStore>(data.absolutePath(),*transport);
    SettingsStore settings(app,data.filePath("settings.json"),error == ERROR_SUCCESS);
    app.setModelStore(models.get());
    if (!app.start(false) || !settings.installForm(models.get())) return 1;
    settings.load();
    return gui.exec();
}
