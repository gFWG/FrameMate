#include "resources/ThreadReturn.h"
#include <QScopeGuard>
#include <QTimer>
#include <ProcessSnapshot.h>

namespace myasr::resources {
namespace {
struct ThreadLookup {
    bool valid{};
    std::optional<FILETIME> birth;
};
// Only needed if both startup handle acquisitions fail. The snapshot is of our
// process alone, and enumerates thread identities without opening a thread by ID.
ThreadLookup lookup(DWORD id) {
    HPSS snapshot{};
    if(PssCaptureSnapshot(GetCurrentProcess(),PSS_CAPTURE_THREADS,0,&snapshot)!=ERROR_SUCCESS) return {};
    auto release=qScopeGuard([&]{PssFreeSnapshot(GetCurrentProcess(),snapshot);});
    HPSSWALK marker{};
    if(PssWalkMarkerCreate(nullptr,&marker)!=ERROR_SUCCESS) return {};
    auto freeMarker=qScopeGuard([&]{PssWalkMarkerFree(marker);});
    PSS_THREAD_ENTRY entry{};
    DWORD status;
    while((status=PssWalkSnapshot(snapshot,PSS_WALK_THREADS,marker,&entry,sizeof(entry)))==ERROR_SUCCESS) {
        if(entry.ThreadId!=id) continue;
        if(!entry.CreateTime.dwHighDateTime && !entry.CreateTime.dwLowDateTime) return {};
        return {true,entry.CreateTime};
    }
    return {status==ERROR_NO_MORE_ITEMS,{}};
}
}
ThreadReturn::ThreadReturn(QThread& thread) : ThreadReturn(thread,[]{
    HANDLE handle{};
    return DuplicateHandle(GetCurrentProcess(),GetCurrentThread(),GetCurrentProcess(),
                           &handle,SYNCHRONIZE,FALSE,0) ? handle : nullptr;
},[](DWORD id){return OpenThread(SYNCHRONIZE,FALSE,id);}) {}

ThreadReturn::ThreadReturn(QThread& thread,Duplicate duplicate,Open open) {
    QObject::connect(&thread,&QThread::started,&thread,
        [this,duplicate=std::move(duplicate),open=std::move(open)] {
            id_=GetCurrentThreadId();
            for(;;) {
                handle_=duplicate();
                if(!handle_) handle_=open(id_);
                if(handle_) return;
                FILETIME born,exit,kernel,user;
                if(GetThreadTimes(GetCurrentThread(),&born,&exit,&kernel,&user)) birth_=born;
                else birth_=lookup(id_).birth;
                if(birth_) return;
                // Under resource exhaustion retry here, while this is still the
                // original thread. Never start an owner with an unbound identity.
                QThread::msleep(50);
            }
        },Qt::DirectConnection);
}
ThreadReturn::~ThreadReturn() { if(handle_) CloseHandle(handle_); }
bool ThreadReturn::returned() const {
    if(handle_) return WaitForSingleObject(handle_,0)==WAIT_OBJECT_0;
    if(!birth_) return false;
    const auto row=lookup(id_);
    // A failed snapshot is inconclusive. An absent or different birth identity
    // in a successful snapshot proves the original thread has returned.
    return row.valid && (!row.birth || CompareFileTime(&*birth_,&*row.birth)!=0);
}
void ThreadReturn::after(QObject* context,std::function<void()> complete) {
    if(returned()) {complete();return;}
    QTimer::singleShot(handle_?5:50,context,[this,context,done=std::move(complete)]() mutable {
        after(context,std::move(done));
    });
}
}
