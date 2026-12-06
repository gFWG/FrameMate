#pragma once
#include <QThread>
#include <QTimer>
#include <qt_windows.h>
#include <functional>

namespace myasr::resources {
// On Windows QThread::finished and even wait(0) can precede CRT thread-local
// destructors. Keep a synchronization handle to this specific native thread.
class ThreadReturn {
public:
    explicit ThreadReturn(QThread& thread) {
        QObject::connect(&thread,&QThread::started,&thread,[this]{
            id_=GetCurrentThreadId();
            DuplicateHandle(GetCurrentProcess(),GetCurrentThread(),GetCurrentProcess(),
                            &handle_,SYNCHRONIZE,FALSE,0);
        },Qt::DirectConnection);
    }
    ~ThreadReturn() { if(handle_) CloseHandle(handle_); }
    ThreadReturn(const ThreadReturn&)=delete;
    ThreadReturn& operator=(const ThreadReturn&)=delete;

    // Called on the GUI after the queued finished signal, which also orders
    // publication of id_ and handle_ from the started callback above.
    void after(QObject* context,std::function<void()> complete) {
        if(returned()) {complete();return;}
        QTimer::singleShot(5,context,[this,context,done=std::move(complete)]() mutable {
            after(context,std::move(done));
        });
    }
private:
    bool returned() {
        if(!handle_) {
            // If a handle could not be duplicated at startup, retry by ID. An
            // invalid ID means the thread no longer exists. Access errors cannot
            // establish its return and are retried while the GUI keeps pumping.
            handle_=OpenThread(SYNCHRONIZE,FALSE,id_);
            if(!handle_) return GetLastError()==ERROR_INVALID_PARAMETER;
        }
        return WaitForSingleObject(handle_,0)==WAIT_OBJECT_0;
    }
    HANDLE handle_{};
    DWORD id_{};
};
}
