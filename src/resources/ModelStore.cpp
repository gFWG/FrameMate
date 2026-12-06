#include "resources/ThreadReturn.h"
#include "resources/ModelStore.h"
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QUuid>
#include <windows.h>
#include <winternl.h>

// The user-mode Windows SDK omits this declaration and the native rename enum.
extern "C" NTSYSAPI NTSTATUS NTAPI NtSetInformationFile(HANDLE,PIO_STATUS_BLOCK,PVOID,ULONG,ULONG);
#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

namespace myasr::resources {
namespace {
LPCWSTR wide(const QString& path) { return reinterpret_cast<LPCWSTR>(path.utf16()); }
struct Close { void operator()(void* h) const { CloseHandle(h); } };
using Handle=std::unique_ptr<void,Close>;
Handle openHandle(const QString& path,DWORD access,DWORD share,DWORD disposition,DWORD flags) {
    auto h=CreateFileW(wide(path),access,share,nullptr,disposition,flags,nullptr);
    return Handle(h==INVALID_HANDLE_VALUE ? nullptr : h);
}
bool regular(HANDLE h,bool directory) {
    BY_HANDLE_FILE_INFORMATION info{};
    return GetFileInformationByHandle(h,&info) && !(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)
        && bool(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)==directory;
}
// Pin every managed directory against rename while operating in its child.
// Never open a junction target, including during cleanup.
struct Directories {
    QString path;
    std::vector<Handle> pins;
    bool enter(QString child,bool create=false,DWORD extraAccess=0) {
        path=path.isEmpty()?child:QDir(path).filePath(child);
        if(create && !CreateDirectoryW(wide(path),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) return false;
        auto h=openHandle(path,FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES|extraAccess,FILE_SHARE_READ,OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT);
        if(!h || !regular(h.get(),true)) return false;
        pins.push_back(std::move(h));
        return true;
    }
};
// A simple leaf with null RootDirectory is resolved in the open source's
// original directory by NT. No second lookup of the parent or link target.
bool renameLeaf(HANDLE handle,const QString& leaf,bool replace=false) {
    const auto path=leaf.toStdWString();
    const DWORD nameBytes=DWORD(path.size()*sizeof(wchar_t));
    std::vector<std::byte> buffer(sizeof(FILE_RENAME_INFO)+nameBytes);
    auto* info=reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    info->ReplaceIfExists=replace;
    info->RootDirectory=nullptr;
    info->FileNameLength=nameBytes;
    std::memcpy(info->FileName,path.data(),nameBytes);
    constexpr ULONG fileRenameInformation=10;
    IO_STATUS_BLOCK result{};
    return NtSetInformationFile(handle,&result,info,ULONG(buffer.size()),fileRenameInformation)>=0;
}
bool lengthIs(HANDLE h,qint64 bytes) {
    LARGE_INTEGER length{};
    return GetFileSizeEx(h,&length) && length.QuadPart==bytes;
}
bool missing() {
    const auto error=GetLastError();
    return error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND;
}
Handle pinFile(const QString& path) {
    return openHandle(path,GENERIC_READ,FILE_SHARE_READ,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT);
}
bool dispose(HANDLE handle) {
    FILE_DISPOSITION_INFO disposition{TRUE};
    return SetFileInformationByHandle(handle,FileDispositionInfo,&disposition,sizeof(disposition));
}
bool writeAll(HANDLE handle,QByteArrayView bytes) {
    DWORD written{};
    return WriteFile(handle,bytes.data(),DWORD(bytes.size()),&written,nullptr) && written==bytes.size();
}
// Late transport callbacks and returned leases can outlive a store. Disconnect
// posting under the same lock used to enqueue onto its worker or GUI object.
struct Gate {
    std::mutex mutex;
    QObject* target{};
    void post(std::function<void()> f) {
        std::lock_guard lock(mutex);
        if(target) QMetaObject::invokeMethod(target,std::move(f),Qt::QueuedConnection);
    }
    void disconnect() { std::lock_guard lock(mutex); target=nullptr; }
};
using Records=QMap<QString,QString>;
const QString indexName="installed.json";
constexpr int maxIndexBytes=16*1024;
const QString markerName=".myasr-install";
const QRegularExpression generationPattern("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\\z");
QByteArray markerData(const QString& id,const QString& generation) {
    return QByteArray("MyASR installation v1\n")+id.toUtf8()+"\n"+generation.toLatin1()+"\n";
}
QByteArray fileIdentity(HANDLE h) {
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(h,&info)) return {};
    return QByteArray::number(info.dwVolumeSerialNumber)+":"+QByteArray::number(info.nFileIndexHigh)
        +":"+QByteArray::number(info.nFileIndexLow)+"\n";
}
const QString repair=QStringLiteral("模型索引不可用，请检查用户目录并修复索引");
}
ModelLease::ModelLease(core::RunKey key,void* handle,std::function<void()> returned)
    :run(key),handle_(handle),returned_(std::move(returned)) {}
ModelLease::~ModelLease() { CloseHandle(handle_); returned_(); }
qint64 ModelLease::read(void* out,qint64 size) {
    if(size<0) return -1;
    DWORD count{};
    return ReadFile(handle_,out,static_cast<DWORD>(std::min<qint64>(size,MAXDWORD)),&count,nullptr)
        ? qint64(count) : -1;
}
bool ModelLease::rewind() { return SetFilePointerEx(handle_,{},nullptr,FILE_BEGIN); }

struct ModelStore::Impl {
    ModelStore& owner;
    QString user;
    QMap<QString,ModelSpec> specs;
    net::Transport& net;
    WriteChunk write;
    QThread thread;
    myasr::resources::ThreadReturn nativeReturn{thread};
    bool threadStopping{}, threadReturned{};
    QObject* worker=new QObject;
    std::shared_ptr<Gate> work=std::make_shared<Gate>(), gui=std::make_shared<Gate>();

    // GUI state and reservations, including acquire requests still in the queue.
    bool loaded{}, usable{}, closing{};
    QSet<QString> removals;
    QString active, downloading, message;
    QStringList recorded, available;
    QMap<QString,int> reservations;
    int acquisitions{},leases{};
    qint64 received{};
    std::shared_ptr<std::atomic_bool> cancellation;

    // File thread state.
    Records records;
    QJsonObject indexEntries;
    struct Candidate {
        QString id, generation, error;
        Directories dirs;
        Handle file;
        QCryptographicHash hash{QCryptographicHash::Sha256};
        qint64 bytes{};
        QElapsedTimer progress;
        net::Transfer transfer{};
        bool committed{}, finishing{}, ownsDir{}, pinnedDir{};
        std::shared_ptr<std::atomic_bool> cancelled;
    };
    std::unique_ptr<Candidate> job;
    QList<std::pair<QString,QString>> retired;

    Impl(ModelStore& host,QString path,net::Transport& transport,const QList<ModelSpec>& catalog,WriteChunk writer)
        :owner(host),user(QDir(path).absolutePath()),net(transport),write(std::move(writer)) {
        if(!write) write=writeAll;
        for(const auto& spec:catalog) specs.insert(spec.id,spec);
        work->target=worker;
        gui->target=&owner;
        worker->moveToThread(&thread);
        QObject::connect(&thread,&QThread::finished,worker,&QObject::deleteLater);
        thread.start();
    }
    bool root(Directories& d,bool create=false) const {
        return d.enter(user) && d.enter("models",create);
    }
    bool installation(Directories& d,const QString& id,const QString& generation) const {
        return root(d) && d.enter(id) && d.enter(generation);
    }
    void load() {
        Directories dirs;
        bool ok=root(dirs,true);
        if(ok) {
            auto h=pinFile(QDir(dirs.path).filePath(indexName));
            if(!h) ok=missing();
            else {
                char buffer[maxIndexBytes+1];
                DWORD n{};
                ok=regular(h.get(),false) && ReadFile(h.get(),buffer,sizeof(buffer),&n,nullptr) && n<sizeof(buffer);
                const auto json=ok ? QJsonDocument::fromJson(QByteArray(buffer,n)) : QJsonDocument{};
                ok=json.isObject();
                indexEntries=json.object();
                for(auto it=indexEntries.begin();ok && it!=indexEntries.end();++it) {
                    const auto spec=specs.constFind(it.key());
                    const auto row=it.value().toObject();
                    const auto generation=row.value("installation").toString();
                    const bool valid=spec!=specs.cend() && generationPattern.match(generation).hasMatch()
                        && row.value("revision")==spec->revision && row.value("id")==spec->id
                        && row.value("sha256").toString().toLatin1()==spec->sha256;
                    if(valid) records.insert(spec->id,generation);
                }
            }
        }
        if(!ok) records.clear();
        if(ok) recover();
        QStringList found;
        for(auto it=records.cbegin();it!=records.cend();++it) {
            Directories pin;
            const auto& spec=specs.value(it.key());
            if(!installation(pin,it.key(),it.value())) continue;
            auto h=pinFile(QDir(pin.path).filePath(spec.filename));
            if(h && regular(h.get(),false) && lengthIs(h.get(),spec.bytes)) found.append(it.key());
        }
        gui->post([this,ok,found,ids=records.keys()]{
            loaded=true; usable=ok; available=found; recorded=ids;
            if(!ok) message=repair;
            emit owner.changed();
        });
    }
    bool commit(const Records& next) {
        Directories dirs;
        if(!root(dirs)) return false;
        QJsonObject entries=indexEntries;
        for(auto it=records.cbegin();it!=records.cend();++it)
            if(!next.contains(it.key())) entries.remove(it.key());
        for(auto it=next.begin();it!=next.end();++it) {
            const auto& spec=specs.value(it.key());
            entries.insert(it.key(),QJsonObject{{"id",it.key()},{"installation",it.value()},
                {"revision",spec.revision},{"sha256",QString::fromLatin1(spec.sha256)}});
        }
        const auto data=QJsonDocument(entries).toJson(QJsonDocument::Compact);
        // load() accepts at most 16 KiB, including preserved rows from newer catalogs.
        if(data.size()>maxIndexBytes) return false;
        const auto candidate=QUuid::createUuid().toString(QUuid::WithoutBraces)+".tmp";
        auto file=openHandle(QDir(dirs.path).filePath(candidate),GENERIC_WRITE|DELETE,0,CREATE_NEW,
                             FILE_FLAG_OPEN_REPARSE_POINT);
        if(!file) return false;
        if(!writeAll(file.get(),data) || !FlushFileBuffers(file.get())
            || !renameLeaf(file.get(),indexName,true)) {
            dispose(file.get());
            return false;
        }
        records=next;
        indexEntries=entries;
        return true;
    }
    enum class Cleanup { Done, Leased, Residue };
    bool matchesMarker(HANDLE h,const QString& id,const QString& generation,HANDLE payload) {
        const auto identity=fileIdentity(payload);
        if(identity.isEmpty()) return false;
        const auto expected=markerData(id,generation)+identity;
        QByteArray bytes(expected.size()+1,Qt::Uninitialized);
        DWORD count{};
        if(!regular(h,false) || !ReadFile(h,bytes.data(),DWORD(bytes.size()),&count,nullptr)) return false;
        bytes.resize(count);
        return bytes==expected;
    }
    Handle openMarker(const QString& path) {
        return openHandle(QDir(path).filePath(markerName),GENERIC_READ|DELETE,0,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT);
    }
    void recover() {
        for(auto it=specs.cbegin();it!=specs.cend();++it) {
            Directories family;
            if(!root(family) || !family.enter(it.key())) continue;
            QDirIterator generations(family.path,QDir::Dirs|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System);
            while(generations.hasNext()) {
                generations.next();
                const auto generation=generations.fileName();
                if(!generationPattern.match(generation).hasMatch()
                    || indexEntries.value(it.key()).toObject().value("installation").toString()==generation) continue;
                Directories dirs;
                if(!root(dirs) || !dirs.enter(it.key()) || !dirs.enter(generation,false,DELETE)) continue;
                auto owned=openMarker(dirs.path);
                if(!owned) continue;
                QDirIterator leaves(dirs.path,QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System);
                bool safe=true;
                QString payload;
                while(leaves.hasNext()) {
                    leaves.next();
                    const auto leaf=leaves.fileName();
                    if(leaf==markerName) continue;
                    if((leaf!="download.part" && leaf!=it->filename) || !payload.isEmpty()) { safe=false; break; }
                    payload=leaf;
                }
                if(!safe || payload.isEmpty()) continue;
                auto file=openHandle(QDir(dirs.path).filePath(payload),DELETE|FILE_READ_ATTRIBUTES,0,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT);
                if(!file || !regular(file.get(),false) || !matchesMarker(owned.get(),it.key(),generation,file.get())
                    || !dispose(file.get())) continue;
                file.reset();
                if(!dispose(owned.get())) continue;
                owned.reset();
                dispose(dirs.pins.back().get());
            }
        }
    }
    Cleanup cleanInstalled(const QString& id,const QString& generation) {
        Directories dirs;
        if(!root(dirs) || !dirs.enter(id) || !dirs.enter(generation,false,DELETE))
            return missing() ? Cleanup::Done : Cleanup::Residue;
        auto owned=openMarker(dirs.path);
        if(!owned && !missing()) return Cleanup::Residue;
        const auto path=QDir(dirs.path).filePath(specs.value(id).filename);
        auto weight=openHandle(path,DELETE|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT);
        if(weight) {
            if(!regular(weight.get(),false) || (owned && !matchesMarker(owned.get(),id,generation,weight.get()))
                || !dispose(weight.get())) return Cleanup::Residue;
            weight.reset();
        } else if(GetLastError()==ERROR_SHARING_VIOLATION) {
            return Cleanup::Leased;
        } else if(!missing() || owned) return Cleanup::Residue;
        if(owned && !dispose(owned.get())) return Cleanup::Residue;
        owned.reset();
        // A nonempty directory has independent contents. Leave it intact.
        return dispose(dirs.pins.back().get()) ? Cleanup::Done : Cleanup::Residue;
    }
    void collect() {
        retired.removeIf([&](const auto& old){return cleanInstalled(old.first,old.second)!=Cleanup::Leased;});
    }
    void finish() {
        auto& j=*job;
        if(!j.committed && j.ownsDir) {
            // CREATE_NEW is the ownership boundary. The same open handle
            // identifies our staging leaf even if publication already renamed it.
            auto owned=j.pinnedDir ? openMarker(j.dirs.path) : Handle{};
            bool markerMatches=owned && j.file && matchesMarker(owned.get(),j.id,j.generation,j.file.get());
            bool clean=!j.file || dispose(j.file.get());
            j.file.reset();
            if(owned && (!markerMatches || !dispose(owned.get()))) clean=false;
            owned.reset();
            if(!j.pinnedDir || !dispose(j.dirs.pins.back().get()) || !clean)
                j.error+=QStringLiteral("；临时文件有残留");
        }
        j.dirs.pins.clear();
        gui->post([this,id=j.id,ok=j.committed,error=j.error]{
            downloading.clear(); cancellation.reset();
            message=ok ? QStringLiteral("安装完成") : error;
            if(ok) {
                if(!available.contains(id)) available.append(id);
                if(!recorded.contains(id)) recorded.append(id);
                emit owner.published(id);
            }
            emit owner.changed();
        });
        job.reset();
    }
    void stop(QString error) {
        auto& j=*job;
        if(j.finishing) return;
        j.error=error; j.finishing=true;
        if(j.transfer) net.cancel(j.transfer);
        else finish();
    }
    void start(const QString& id,std::shared_ptr<std::atomic_bool> cancelled) {
        job=std::make_unique<Candidate>();
        auto& j=*job;
        j.id=id; j.cancelled=std::move(cancelled);
        j.generation=QUuid::createUuid().toString(QUuid::WithoutBraces);
        if(!root(j.dirs) || !j.dirs.enter(id,true)) return stop(QStringLiteral("无法打开模型目录"));
        const QString path=QDir(j.dirs.path).filePath(j.generation);
        if(!CreateDirectoryW(wide(path),nullptr)) return stop(QStringLiteral("无法新建安装目录"));
        j.ownsDir=true;
        if(!j.dirs.enter(j.generation,false,DELETE)) return stop(QStringLiteral("无法锁定安装目录"));
        j.pinnedDir=true;
        ULARGE_INTEGER free{};
        if(!GetDiskFreeSpaceExW(wide(path),&free,nullptr,nullptr) || free.QuadPart<specs.value(id).bytes)
            return stop(QStringLiteral("可用磁盘空间不足"));
        j.file=openHandle(QDir(path).filePath("download.part"),GENERIC_WRITE|FILE_READ_ATTRIBUTES|DELETE,0,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT);
        if(!j.file) return stop(QStringLiteral("无法创建下载文件"));
        const auto identity=fileIdentity(j.file.get());
        auto ownership=openHandle(QDir(path).filePath(markerName),GENERIC_WRITE|DELETE,0,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT);
        if(identity.isEmpty() || !ownership || !writeAll(ownership.get(),markerData(id,j.generation)+identity)
            || !FlushFileBuffers(ownership.get())) {
            if(ownership) dispose(ownership.get());
            return stop(QStringLiteral("无法创建安装标记"));
        }
        ownership.reset();
        if(*j.cancelled) return stop(QStringLiteral("已取消下载"));
        j.progress.start();
        j.transfer=net.start(net::Download{specs.value(id).url().toStdString()},
            [gate=work,this](net::Transfer transfer,net::Event event){
                gate->post([this,transfer,event=std::move(event)]{ consume(transfer,event); });
            });
        if(!j.transfer) stop(QStringLiteral("无法启动下载"));
    }
    void publish() {
        auto& j=*job;
        const auto spec=specs.value(j.id);
        if(j.bytes!=spec.bytes || j.hash.result().toHex()!=spec.sha256)
            return stop(QStringLiteral("模型长度或 SHA-256 校验失败"));
        if(!FlushFileBuffers(j.file.get())) return stop(QStringLiteral("写入模型文件失败"));
        // The final cancellation observation starts the indivisible publish phase.
        if(*j.cancelled) return stop(QStringLiteral("已取消下载"));
        if(!renameLeaf(j.file.get(),spec.filename))
            return stop(QStringLiteral("无法发布模型文件"));
        auto next=records;
        const auto old=next.value(j.id);
        next[j.id]=j.generation;
        if(!commit(next)) return stop(QStringLiteral("模型索引写入失败"));
        j.committed=true;
        j.file.reset();
        j.dirs.pins.clear();
        if(!old.isEmpty()) retired.append({j.id,old});
        collect();
        stop({});
    }
    void consume(net::Transfer transfer,const net::Event& event) {
        if(!job || job->transfer!=transfer) return;
        auto& j=*job;
        using net::Stage;
        if(event.stage==Stage::Released) {
            if(!j.finishing) j.error=QStringLiteral("下载连接已关闭");
            return finish();
        }
        if(j.finishing) return;
        if(*j.cancelled) return stop(QStringLiteral("已取消下载"));
        switch(event.stage) {
        case Stage::Sent: net.headers(transfer); break;
        case Stage::Headers:
            if(event.status!=200) return stop(QStringLiteral("下载失败 HTTP %1").arg(event.status));
            net.read(transfer); break;
        case Stage::Data: {
            if(event.data.empty()) return publish();
            const auto count=event.data.size();
            if(count>static_cast<size_t>(specs.value(j.id).bytes-j.bytes)) return stop(QStringLiteral("模型超过预期大小"));
            QByteArrayView chunk(reinterpret_cast<const char*>(event.data.data()),qsizetype(count));
            if(!write(j.file.get(),chunk))
                return stop(QStringLiteral("模型写盘失败"));
            j.hash.addData(chunk);
            j.bytes+=chunk.size();
            if(j.progress.elapsed()>=100 || j.bytes==specs.value(j.id).bytes) {
                j.progress.restart();
                gui->post([this,n=j.bytes]{received=n; emit owner.changed();});
            }
            net.read(transfer); break;
        }
        default: stop(QStringLiteral("下载请求失败")); break;
        }
    }
    AcquireResult verify(core::RunKey run,const QString& id,std::function<void()> returned) {
        if(!records.contains(id)) return {AcquireStatus::Missing};
        Directories dirs;
        if(!installation(dirs,id,records.value(id))) return {missing()?AcquireStatus::Missing:AcquireStatus::IoError};
        auto spec=specs.value(id);
        auto h=pinFile(QDir(dirs.path).filePath(spec.filename));
        if(!h) return {missing()?AcquireStatus::Missing:AcquireStatus::IoError};
        if(!regular(h.get(),false) || !lengthIs(h.get(),spec.bytes)) return {AcquireStatus::Damaged};
        QCryptographicHash hash(QCryptographicHash::Sha256);
        char block[65536]; DWORD n{};
        do {
            if(!ReadFile(h.get(),block,sizeof(block),&n,nullptr)) return {AcquireStatus::IoError};
            hash.addData(QByteArrayView(block,n));
        } while(n);
        if(hash.result().toHex()!=spec.sha256) return {AcquireStatus::Damaged};
        if(!SetFilePointerEx(h.get(),{},nullptr,FILE_BEGIN)) return {AcquireStatus::IoError};
        return {AcquireStatus::Verified,std::make_shared<ModelLease>(run,h.release(),std::move(returned))};
    }
};


ModelStore::ModelStore(QString user,net::Transport& transport,QList<ModelSpec> catalog,WriteChunk write)
    :d(std::make_unique<Impl>(*this,std::move(user),transport,catalog,std::move(write))) {
    connect(&d->thread,&QThread::finished,this,[this]{
        d->nativeReturn.after(this,[this]{d->threadReturned=true;emit changed();});
    },Qt::QueuedConnection);
    d->work->post([this]{d->load();});
}
ModelStore::~ModelStore() {
    d->gui->disconnect();
    d->work->disconnect();
    if (!d->threadStopping) QMetaObject::invokeMethod(d->worker,[this]{
        if(d->job) {
            if(d->job->transfer) d->net.cancel(d->job->transfer);
            d->finish();
        }
    },Qt::BlockingQueuedConnection);
    d->thread.quit();
    d->thread.wait();
}
bool ModelStore::ready() const { return d->loaded && d->usable && !d->closing; }
bool ModelStore::pending() const {
    return !d->loaded || !d->downloading.isEmpty() || !d->removals.isEmpty() || d->acquisitions || d->leases;
}
bool ModelStore::installed(const QString& id) const { return d->available.contains(id); }
bool ModelStore::canRemove(const QString& id) const {
    return ready() && d->downloading!=id && !d->removals.contains(id) && d->recorded.contains(id) && d->active!=id && d->reservations.value(id)==0;
}
QVariantMap ModelStore::state() const {
    QStringList removable;
    for(const auto& id:d->recorded) if(canRemove(id)) removable.append(id);
    return {{"installed",d->available},{"recorded",d->recorded},{"removable",removable},
            {"download",d->downloading},{"received",d->received},{"total",d->specs.value(d->downloading).bytes},
            {"canInstall",ready() && d->downloading.isEmpty() && d->removals.isEmpty()},{"message",d->message}};
}
void ModelStore::setActiveModel(QString id) {
    if(d->active==id) return;
    d->active=std::move(id);
    emit changed();
}
void ModelStore::install(QString id) {
    if(!ready() || !d->downloading.isEmpty() || !d->removals.isEmpty() || !d->specs.contains(id)) return;
    d->downloading=id; d->received=0; d->message.clear();
    d->cancellation=std::make_shared<std::atomic_bool>(false);
    d->work->post([this,id,c=d->cancellation]{d->start(id,c);});
    emit changed();
}
void ModelStore::cancel() {
    if(!d->cancellation || d->cancellation->exchange(true)) return;
    d->work->post([this,c=d->cancellation]{
        if(d->job && d->job->cancelled==c) d->stop(QStringLiteral("已取消下载"));
    });
}
bool ModelStore::finishShutdown() {
    if (!d->closing || pending()) return false;
    if (!d->threadStopping) { d->threadStopping=true; d->work->disconnect(); d->thread.quit(); }
    return d->threadReturned;
}
void ModelStore::shutdown() {
    d->closing=true;
    cancel();
    emit changed();
}
void ModelStore::remove(QString id) {
    if(!canRemove(id)) return;
    d->removals.insert(id);
    d->message.clear();
    d->work->post([this,id]{
        auto next=d->records;
        const auto generation=next.take(id);
        bool ok=!generation.isEmpty() && d->commit(next);
        bool cleaned=ok && d->cleanInstalled(id,generation)==Impl::Cleanup::Done;
        d->gui->post([this,id,ok,cleaned]{
            if(ok) { d->available.removeAll(id); d->recorded.removeAll(id); }
            d->message=!ok ? QStringLiteral("移除索引失败") :
                cleaned ? QStringLiteral("已删除模型") : QStringLiteral("记录已删除，安装文件有残留");
            d->removals.remove(id);
            emit changed();
        });
    });
    emit changed();
}
void ModelStore::acquire(core::RunKey run,QString id,std::function<bool()> currentRun,
                         std::function<void(AcquireResult)> completion) {
    if(d->closing || !currentRun()) { completion({AcquireStatus::Stale}); return; }
    ++d->acquisitions;
    ++d->reservations[id];
    d->work->post([this,run,id,currentRun=std::move(currentRun),completion=std::move(completion)]{
        auto result=d->verify(run,id,[this,id,gate=d->gui]{
            gate->post([this,id]{
                // The handle is closed. Retry deferred cleanup before lifting the exit fence.
                d->work->post([this,id]{
                    d->collect();
                    d->gui->post([this,id]{--d->reservations[id]; --d->leases; emit changed();});
                });
            });
        });
        d->gui->post([this,id,result=std::move(result),currentRun,completion]() mutable {
            --d->acquisitions;
            if(result.lease) ++d->leases;
            else --d->reservations[id];
            if(d->closing || !currentRun()) result={AcquireStatus::Stale};
            else if(result.status==AcquireStatus::Damaged || result.status==AcquireStatus::Missing) {
                d->available.removeAll(id);
            }
            completion(std::move(result));
            emit changed();
        });
    });
    emit changed();
}
} // namespace myasr::resources
