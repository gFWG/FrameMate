#pragma once
#include <QThread>
#include <QTimer>
#include <functional>

namespace myasr::resources {
// QThread::finished can precede deferred QObject and thread-local destructors.
// On Windows wait(0) also checks that the native thread has actually returned.
inline void afterThreadReturn(QThread& thread,QObject* context,std::function<void()> completed) {
    if(thread.wait(0)) { completed(); return; }
    QTimer::singleShot(5,context,[&thread,context,done=std::move(completed)]() mutable {
        afterThreadReturn(thread,context,std::move(done));
    });
}
}
