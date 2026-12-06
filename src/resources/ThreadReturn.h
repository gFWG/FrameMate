#pragma once
#include <QThread>
#include <qt_windows.h>
#include <functional>
#include <optional>

namespace myasr::resources {
// Bind proof of native return on the original thread, before its ID can be recycled.
class ThreadReturn {
public:
    using Duplicate=std::function<HANDLE()>;
    using Open=std::function<HANDLE(DWORD)>;
    explicit ThreadReturn(QThread&);
    ThreadReturn(QThread&,Duplicate,Open);
    ~ThreadReturn();
    ThreadReturn(const ThreadReturn&)=delete;
    ThreadReturn& operator=(const ThreadReturn&)=delete;
    void after(QObject* context,std::function<void()> complete);
private:
    bool returned() const;
    HANDLE handle_{};
    DWORD id_{};
    std::optional<FILETIME> birth_;
};
}
