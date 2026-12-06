#include "resources/ModelStore.h"
#include "resources/SettingsStore.h"
#include <QQuickItem>
#include <QProcess>
#include <QJsonObject>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QTemporaryDir>
#include <QtTest>
#include <windows.h>
#include <mmsystem.h>
#include <QScopeGuard>
#include <thread>

using namespace myasr;
using namespace resources;
class Stream final : public net::Transport {
public:
    QByteArray payload = "abc";
    std::atomic_bool hold{}, delayRelease{}, awaitingRelease{}, holdEof{}, waitingAtEof{};
    QString sourcePath;
    std::unique_ptr<QFile> source;
    net::Sink sink;
    net::Transfer serial{};
    qsizetype offset{};
    net::Transfer start(net::Request request, net::Sink next) override {
        if (!std::holds_alternative<net::Download>(request)) return 0;
        sink = std::move(next);
        if(!sourcePath.isEmpty()) {
            source=std::make_unique<QFile>(sourcePath);
            if(!source->open(QIODevice::ReadOnly)) return 0;
        }
        offset = 0;
        sink(++serial,{net::Stage::Sent});
        return serial;
    }
    void headers(net::Transfer id) override {
        sink(id,{net::Stage::Headers,0,200});
    }
    void read(net::Transfer id) override {
        if (hold) return;
        auto chunk = source ? source->read(65536) : payload.mid(offset, 65536);
        if(chunk.isEmpty() && holdEof) { waitingAtEof=true; return; }
        offset += chunk.size();
        net::Event event{net::Stage::Data};
        event.data.assign(chunk.begin(),chunk.end());
        sink(id,std::move(event));
    }
    void cancel(net::Transfer id) override {
        source.reset();
        if(delayRelease) awaitingRelease=true;
        else sink(id,{net::Stage::Released});
    }
    void write(net::Transfer,net::Buffer,net::Lane) override { QFAIL("unexpected upload"); }
};
class ModelTransaction : public QObject {
    Q_OBJECT
private slots:
    void transactions() {
        QTemporaryDir user;
        Stream stream;
        auto spec=modelCatalog().front();
        spec.bytes=3;
        spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
        std::atomic_bool diskFull{};
        auto write=[&](void* h,QByteArrayView bytes){
            if(diskFull) { SetLastError(ERROR_DISK_FULL); return false; }
            DWORD n{};
            return WriteFile(h,bytes.data(),DWORD(bytes.size()),&n,nullptr) && n==bytes.size();
        };
        ModelStore store(user.path(),stream,{spec},write);
        QTRY_VERIFY(store.ready());
        store.install(spec.id);
        QTRY_VERIFY(!store.pending());
        QVERIFY2(store.installed(spec.id),qPrintable(store.state()["message"].toString()));
        const QString index=user.filePath("models/installed.json");
        QFile record(index);
        QVERIFY(record.open(QIODevice::ReadOnly));
        const auto previous=record.readAll();
        record.close();
        auto unchanged=[&]{
            QVERIFY(record.open(QIODevice::ReadOnly));
            QCOMPARE(record.readAll(),previous);
            record.close();
        };
        stream.payload="bad";
        store.install(spec.id);
        QTRY_VERIFY(!store.pending());
        unchanged();
        stream.payload="abc";
        diskFull=true;
        store.install(spec.id);
        QTRY_VERIFY(!store.pending());
        unchanged();
        diskFull=false;
        HANDLE deny=CreateFileW(reinterpret_cast<LPCWSTR>(index.utf16()),GENERIC_READ,FILE_SHARE_READ,
                                nullptr,OPEN_EXISTING,0,nullptr);
        QVERIFY(deny!=INVALID_HANDLE_VALUE);
        store.install(spec.id);
        QTRY_VERIFY(!store.pending());
        unchanged();
        store.remove(spec.id);
        QTRY_VERIFY(!store.pending());
        unchanged();
        CloseHandle(deny);
        stream.holdEof=true;
        store.install(spec.id);
        QTRY_VERIFY(stream.waitingAtEof.load());
        store.cancel();
        stream.holdEof=false;
        QTRY_VERIFY(!store.pending());
        unchanged();
        store.cancel();
        unchanged();

        std::shared_ptr<ModelLease> lease;
        store.acquire({1,1},spec.id,[]{return true;},[&](AcquireResult result){lease=result.lease;});
        QVERIFY(!store.canRemove(spec.id));
        QTRY_VERIFY(lease);
        QVERIFY(!store.canRemove(spec.id));
        char bytes[3]{};
        QCOMPARE(lease->read(bytes,3),3);
        QCOMPARE(QByteArray(bytes,3),QByteArray("abc"));
        auto row=QJsonDocument::fromJson(previous).object().value(spec.id).toObject();
        const auto oldFile=user.filePath("models/"+spec.id+"/"+row["installation"].toString()+"/"+spec.filename);
        stream.hold=false;
        stream.delayRelease=true;
        store.install(spec.id);
        QTRY_VERIFY(stream.awaitingRelease.load());
        // Index already committed, transport still owns its final callback.
        store.cancel();
        QVERIFY(QFile::exists(oldFile));
        stream.sink(stream.serial,{net::Stage::Released});
        QTRY_VERIFY(store.state()["download"].toString().isEmpty());
        stream.delayRelease=false;
        lease.reset();
        QTRY_VERIFY(!QFile::exists(oldFile));
        QTRY_VERIFY(store.canRemove(spec.id));
        store.setActiveModel(spec.id);
        QVERIFY(!store.canRemove(spec.id));
        store.setActiveModel({});
        bool stale=false;
        bool current=true;
        store.acquire({1,2},spec.id,[&]{return std::exchange(current,false);},[&](AcquireResult r){stale=!r.lease;});
        QTRY_VERIFY(stale);
        QTRY_VERIFY(store.canRemove(spec.id));
        store.remove(spec.id);
        QTRY_VERIFY(!store.pending());
        QVERIFY(!store.installed(spec.id));
    }
    void pinsDirectories() {
        QTemporaryDir temp;
        auto user=temp.filePath("user");
        QVERIFY(QDir().mkpath(user));
        Stream stream;
        stream.holdEof=true;
        ModelStore store(user,stream);
        QTRY_VERIFY(store.ready());
        store.install(modelCatalog().front().id);
        QTRY_VERIFY(stream.waitingAtEof.load());
        const auto root=QDir(user).filePath("models");
        const auto family=QDir(root).filePath(modelCatalog().front().id);
        const auto generations=QDir(family).entryList(QDir::Dirs|QDir::NoDotAndDotDot);
        QCOMPARE(generations.size(),1);
        for(const auto& path:QStringList{user,root,family,QDir(family).filePath(generations.first())}) {
            const auto from=reinterpret_cast<LPCWSTR>(path.utf16());
            auto h=CreateFileW(from,DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,
                               OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            const auto error=GetLastError();
            if(h!=INVALID_HANDLE_VALUE) CloseHandle(h);
            QVERIFY(h==INVALID_HANDLE_VALUE);
            QCOMPARE(error,DWORD(ERROR_SHARING_VIOLATION));
            const QString dest=path+"-moved";
            QVERIFY(!MoveFileExW(from,reinterpret_cast<LPCWSTR>(dest.utf16()),0));
        }
        store.cancel();
        QTRY_VERIFY(!store.pending());
        QVERIFY(QDir().rename(user,temp.filePath("released")));
    }
    void preservesForeignFile() {
        QTemporaryDir user;
        Stream stream;
        auto spec=modelCatalog().front();
        spec.bytes=3;
        spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
        ModelStore store(user.path(),stream,{spec});
        QTRY_VERIFY(store.ready());
        store.install(spec.id);
        QTRY_VERIFY(!store.pending());
        QVERIFY2(store.installed(spec.id),qPrintable(store.state()["message"].toString()));
        QDir family(user.filePath("models/"+spec.id));
        const auto generations=family.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
        QCOMPARE(generations.size(),1);
        QFile foreign(family.filePath(generations.first()+"/download.part"));
        QVERIFY(foreign.open(QIODevice::NewOnly|QIODevice::WriteOnly));
        QCOMPARE(foreign.write("independent"),11);
        foreign.close();
        store.remove(spec.id);
        QTRY_VERIFY(!store.pending());
        QVERIFY(!store.installed(spec.id));
        QVERIFY(foreign.open(QIODevice::ReadOnly));
        QCOMPARE(foreign.readAll(),"independent");
        QVERIFY(store.state()["message"].toString().contains(QStringLiteral("残留")));
        foreign.close();
        stream.holdEof=true;
        store.install(spec.id);
        QTRY_VERIFY(stream.waitingAtEof.load());
        auto current=family.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
        current.removeAll(generations.first());
        QCOMPARE(current.size(),1);
        QFile conflict(family.filePath(current.first()+"/"+spec.filename));
        QVERIFY(conflict.open(QIODevice::NewOnly|QIODevice::WriteOnly));
        QCOMPARE(conflict.write("external"),8);
        conflict.close();
        stream.sink(stream.serial,{net::Stage::Data});
        QTRY_VERIFY(!store.pending());
        QVERIFY(!store.installed(spec.id));
        QVERIFY(conflict.open(QIODevice::ReadOnly));
        QCOMPARE(conflict.readAll(),"external");
    }
    void independentRemoval() {
        QTemporaryDir user;
        Stream stream;
        auto specs=modelCatalog();
        for(auto& spec:specs) {
            spec.bytes=3;
            spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
        }
        ModelStore store(user.path(),stream,specs);
        QTRY_VERIFY(store.ready());
        store.install(specs[0].id);
        QTRY_VERIFY(!store.pending());
        stream.hold=true;
        store.install(specs[1].id);
        QVERIFY(store.canRemove(specs[0].id));
        store.remove(specs[0].id);
        QTRY_VERIFY(!store.installed(specs[0].id));
        QVERIFY(store.pending());
        store.shutdown();
        QTRY_VERIFY(!store.pending());
    }
    void restartAndIntegrity() {
        QTemporaryDir user;
        Stream stream;
        auto spec=modelCatalog().front();
        spec.bytes=3;
        spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
        {
            ModelStore first(user.path(),stream,{spec});
            QTRY_VERIFY(first.ready());
            first.install(spec.id);
            QTRY_VERIFY(!first.pending());
            QVERIFY(first.installed(spec.id));
        }
        QProcess interrupted;
        interrupted.start(QCoreApplication::applicationFilePath(),{"--interrupt-install",user.path()});
        QVERIFY(interrupted.waitForFinished(10000));
        QCOMPARE(interrupted.exitCode(),17);
        QDir family(user.filePath("models/"+spec.id));
        auto generations=family.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
        QCOMPARE(generations.size(),2);
        QString interruptedDir;
        for(const auto& generation:generations)
            if(QFile::exists(family.filePath(generation+"/download.part"))) interruptedDir=family.filePath(generation);
        QVERIFY(!interruptedDir.isEmpty());
        {
            ModelStore recovered(user.path(),stream,{spec});
            QTRY_VERIFY(recovered.ready());
            QVERIFY(!QFile::exists(interruptedDir));
            QVERIFY(recovered.installed(spec.id));
            std::shared_ptr<ModelLease> lease;
            recovered.acquire({1,1},spec.id,[]{return true;},[&](AcquireResult r){lease=r.lease;});
            QTRY_VERIFY(lease);
            lease.reset();
            QTRY_VERIFY(!recovered.pending());
        }
        interrupted.start(QCoreApplication::applicationFilePath(),{"--interrupt-install",user.path()});
        QVERIFY(interrupted.waitForFinished(10000));
        QCOMPARE(interrupted.exitCode(),17);
        generations=family.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
        for(const auto& generation:generations)
            if(QFile::exists(family.filePath(generation+"/download.part"))) interruptedDir=family.filePath(generation);
        QVERIFY(QFile::rename(QDir(interruptedDir).filePath("download.part"),QDir(interruptedDir).filePath(spec.filename)));
        {
            ModelStore recovered(user.path(),stream,{spec});
            QTRY_VERIFY(recovered.ready());
            QVERIFY(recovered.installed(spec.id));
            QVERIFY(!QFile::exists(interruptedDir));
        }
        // A crash after rename and before index replacement also leaves a complete unreferenced weight.
        const QString orphan=user.filePath("models/"+spec.id+"/a461640d-ea0d-45e1-a6c0-a687cc3db533");
        QVERIFY(QDir().mkpath(orphan));
        QFile manual(QDir(orphan).filePath(spec.filename));
        QVERIFY(manual.open(QIODevice::WriteOnly));
        manual.write("abc"); manual.close();
        QFile index(user.filePath("models/installed.json"));
        QVERIFY(index.open(QIODevice::ReadOnly));
        auto entries=QJsonDocument::fromJson(index.readAll()).object();
        index.close();
        auto row=entries[spec.id].toObject();
        QFile indexed(user.filePath("models/"+spec.id+"/"+row["installation"].toString()+"/"+spec.filename));
        QVERIFY(indexed.open(QIODevice::WriteOnly));
        indexed.write("bad"); indexed.close();
        {
            ModelStore restart(user.path(),stream,{spec});
            QTRY_VERIFY(restart.ready());
            QVERIFY(restart.installed(spec.id));
            bool damaged=false;
            restart.acquire({2,1},spec.id,[]{return true;},[&](AcquireResult r){damaged=r.status==AcquireStatus::Damaged;});
            QTRY_VERIFY(damaged);
            QVERIFY(!restart.installed(spec.id));
            restart.remove(spec.id);
            QTRY_VERIFY(!restart.pending());
            QVERIFY(manual.exists());
        }
        {
            ModelStore restart(user.path(),stream,{spec});
            QTRY_VERIFY(restart.ready());
            QVERIFY(!restart.installed(spec.id));
            QVERIFY(!restart.canRemove(spec.id));
        }
        row["installation"]="../escape";
        entries[spec.id]=row;
        QVERIFY(index.open(QIODevice::WriteOnly));
        index.write(QJsonDocument(entries).toJson()); index.close();
        ModelStore corrupt(user.path(),stream,{spec});
        QTRY_VERIFY(!corrupt.pending());
        QVERIFY(corrupt.ready());
        QVERIFY(!corrupt.installed(spec.id));
        QVERIFY(manual.exists());
    }
    void isolatesInvalidIndexRows() {
        QTemporaryDir user;
        Stream stream;
        auto specs=modelCatalog();
        for(auto& spec:specs) {
            spec.bytes=3;
            spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
        }
        {
            ModelStore store(user.path(),stream,specs);
            QTRY_VERIFY(store.ready());
            store.install(specs[0].id);
            QTRY_VERIFY(!store.pending());
            QVERIFY(store.installed(specs[0].id));
        }
        QFile index(user.filePath("models/installed.json"));
        QVERIFY(index.open(QIODevice::ReadOnly));
        auto rows=QJsonDocument::fromJson(index.readAll()).object();
        index.close();
        rows[specs[1].id]=QJsonObject{{"installation","../outside"}};
        rows["future-model"]=QJsonObject{{"revision","future"}};
        QVERIFY(index.open(QIODevice::WriteOnly|QIODevice::Truncate));
        QCOMPARE(index.write(QJsonDocument(rows).toJson()),qint64(QJsonDocument(rows).toJson().size()));
        index.close();
        {
            ModelStore store(user.path(),stream,specs);
            QTRY_VERIFY(store.ready());
            QVERIFY(store.installed(specs[0].id));
            QVERIFY(!store.installed(specs[1].id));
            store.install(specs[1].id);
            QTRY_VERIFY(!store.pending());
            QVERIFY(store.installed(specs[1].id));
            QVERIFY(store.installed(specs[0].id));
        }
        QVERIFY(index.open(QIODevice::ReadOnly));
        const auto updated=QJsonDocument::fromJson(index.readAll()).object();
        QCOMPARE(updated.value("future-model"),rows.value("future-model"));
    }
    void recoveryPreservesReplacedPayload() {
        QTemporaryDir user;
        Stream stream;
        auto spec=modelCatalog().front();
        spec.bytes=3;
        spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
        QProcess interrupted;
        interrupted.start(QCoreApplication::applicationFilePath(),{"--interrupt-install",user.path()});
        QVERIFY(interrupted.waitForFinished(10000));
        QCOMPARE(interrupted.exitCode(),17);
        QDir family(user.filePath("models/"+spec.id));
        const auto generations=family.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
        QCOMPARE(generations.size(),1);
        const auto payload=family.filePath(generations.first()+"/download.part");
        QVERIFY(QFile::rename(payload,user.filePath("saved-original")));
        QFile replacement(payload);
        QVERIFY(replacement.open(QIODevice::WriteOnly|QIODevice::NewOnly));
        QCOMPARE(replacement.write("foreign"),7);
        replacement.close();
        ModelStore recovered(user.path(),stream,{spec});
        QTRY_VERIFY(recovered.ready());
        QVERIFY(replacement.open(QIODevice::ReadOnly));
        QCOMPARE(replacement.readAll(),QByteArray("foreign"));
    }
    void indexedReplacementIsPreserved() {
        for(const bool reinstall:{false,true}) {
            QTemporaryDir user;
            Stream stream;
            auto spec=modelCatalog().front();
            spec.bytes=3;
            spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
            ModelStore store(user.path(),stream,{spec});
            QTRY_VERIFY(store.ready());
            store.install(spec.id);
            QTRY_VERIFY(!store.pending());
            QVERIFY(store.installed(spec.id));
            QFile index(user.filePath("models/installed.json"));
            QVERIFY(index.open(QIODevice::ReadOnly));
            const auto generation=QJsonDocument::fromJson(index.readAll()).object().value(spec.id)
                .toObject().value("installation").toString();
            index.close();
            const auto path=user.filePath("models/"+spec.id+"/"+generation+"/"+spec.filename);
            QVERIFY(QFile::rename(path,user.filePath("saved-original")));
            QFile replacement(path);
            QVERIFY(replacement.open(QIODevice::NewOnly|QIODevice::WriteOnly));
            QCOMPARE(replacement.write("foreign"),7);
            replacement.close();
            if(reinstall) store.install(spec.id); else store.remove(spec.id);
            QTRY_VERIFY(!store.pending());
            QVERIFY(replacement.open(QIODevice::ReadOnly));
            QCOMPARE(replacement.readAll(),QByteArray("foreign"));
        }
    }
    void oversizedCommitKeepsReadableIndex() {
        QTemporaryDir user;
        Stream stream;
        auto specs=modelCatalog();
        for(auto& spec:specs) {
            spec.bytes=3;
            spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
        }
        {
            ModelStore store(user.path(),stream,specs);
            QTRY_VERIFY(store.ready());
            store.install(specs[0].id);
            QTRY_VERIFY(!store.pending());
            QVERIFY(store.installed(specs[0].id));
        }
        QFile index(user.filePath("models/installed.json"));
        QVERIFY(index.open(QIODevice::ReadOnly));
        auto rows=QJsonDocument::fromJson(index.readAll()).object();
        index.close();
        rows["future-model"]=QString();
        const auto base=QJsonDocument(rows).toJson(QJsonDocument::Compact).size();
        QVERIFY(base<16370);
        rows["future-model"]=QString(16370-base,QLatin1Char('x'));
        const auto before=QJsonDocument(rows).toJson(QJsonDocument::Compact);
        QCOMPARE(before.size(),16370);
        QVERIFY(index.open(QIODevice::WriteOnly|QIODevice::Truncate));
        QCOMPARE(index.write(before),before.size());
        index.close();
        {
            ModelStore store(user.path(),stream,specs);
            QTRY_VERIFY(store.ready());
            QVERIFY(store.installed(specs[0].id));
            store.install(specs[1].id);
            QTRY_VERIFY(!store.pending());
            QVERIFY(!store.installed(specs[1].id));
        }
        QVERIFY(index.open(QIODevice::ReadOnly));
        QCOMPARE(index.readAll(),before);
        index.close();
        ModelStore restart(user.path(),stream,specs);
        QTRY_VERIFY(restart.ready());
        QVERIFY(restart.installed(specs[0].id));
    }
    void rejectsDirectoryJunction() {
        QTemporaryDir temp;
        const auto user=temp.filePath("user"), outside=temp.filePath("outside");
        QVERIFY(QDir().mkpath(user));
        QVERIFY(QDir().mkpath(outside));
        const auto junction=QDir(user).filePath("models");
        QCOMPARE(QProcess::execute("cmd.exe",{"/d","/c","mklink","/J",QDir::toNativeSeparators(junction),
                                              QDir::toNativeSeparators(outside)}),0);
        Stream stream;
        ModelStore store(user,stream);
        QTRY_VERIFY(!store.pending());
        QVERIFY(!store.ready());
        store.install(modelCatalog().front().id);
        QVERIFY(!store.pending());
        QVERIFY(QDir(outside).isEmpty());
        QVERIFY(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(junction.utf16())));
    }
    void literalIndexEntry() {
        QTemporaryDir temp;
        const auto user=temp.filePath("user");
        QVERIFY(QDir().mkpath(user));
        QFile sentinel(temp.filePath("outside.txt"));
        QVERIFY(sentinel.open(QIODevice::NewOnly|QIODevice::WriteOnly));
        QCOMPARE(sentinel.write("{}"),2);
        sentinel.close();
        auto spec=modelCatalog().front();
        spec.bytes=3;
        spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
        Stream stream;
        ModelStore store(user,stream,{spec});
        QTRY_VERIFY(store.ready());
        const auto index=QDir(user).filePath("models/installed.json");
        const auto linkPath=QDir::toNativeSeparators(index).toStdWString();
        const auto target=QDir::toNativeSeparators(sentinel.fileName()).toStdWString();
        const bool symbolic=CreateSymbolicLinkW(linkPath.c_str(),target.c_str(),SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE);
        const auto outside=temp.filePath("outside");
        if(!symbolic) {
            QCOMPARE(GetLastError(),DWORD(ERROR_PRIVILEGE_NOT_HELD));
            // This account may create directory junctions without file-symlink privileges.
            QVERIFY(QDir().mkpath(outside));
            QVERIFY(QFile::copy(sentinel.fileName(),QDir(outside).filePath("keep")));
            QCOMPARE(QProcess::execute("cmd.exe",{"/d","/c","mklink","/J",QDir::toNativeSeparators(index),
                                                  QDir::toNativeSeparators(outside)}),0);
        }
        {
            ModelStore startup(user,stream,{spec});
            QTRY_VERIFY(!startup.pending());
            QVERIFY(!startup.ready());
        }
        store.install(spec.id);
        QTRY_VERIFY(!store.pending());
        if(!symbolic) {
            QVERIFY(!store.installed(spec.id));
            QFile keep(QDir(outside).filePath("keep"));
            QVERIFY(keep.open(QIODevice::ReadOnly));
            QCOMPARE(keep.readAll(),"{}");
            QVERIFY(RemoveDirectoryW(linkPath.c_str()));
            // Also verify successful literal replacement of a shared file entry.
            QVERIFY(CreateHardLinkW(linkPath.c_str(),target.c_str(),nullptr));
            store.install(spec.id);
            QTRY_VERIFY(!store.pending());
        }
        QVERIFY(sentinel.open(QIODevice::ReadOnly));
        QCOMPARE(sentinel.readAll(),"{}");
        QVERIFY2(store.installed(spec.id),qPrintable(store.state()["message"].toString()));
        auto attributes=GetFileAttributesW(linkPath.c_str());
        QVERIFY(attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_REPARSE_POINT));
        QFile record(index);
        QVERIFY(record.open(QIODevice::ReadOnly));
        QVERIFY(QJsonDocument::fromJson(record.readAll()).object().contains(spec.id));
    }
    void realLease() {
        const QString weight=qEnvironmentVariable("MYASR_BASE_MODEL");
        if(weight.isEmpty()) QSKIP("Provide MYASR_BASE_MODEL to verify the pinned production weight");
        QTemporaryDir temp;
        const QString user=temp.filePath(QStringLiteral("用户 模型"));
        QVERIFY(QDir().mkpath(user));
        Stream stream;
        stream.sourcePath=weight;
        const auto spec=modelCatalog().at(1);
        QCOMPARE(spec.bytes,59707625);
        QCOMPARE(spec.sha256,"422f1ae452ade6f30a004d7e5c6a43195e4433bc370bf23fac9cc591f01a8898");
        ModelStore store(user,stream);
        QTRY_VERIFY(store.ready());
        store.install(spec.id);
        QTRY_VERIFY_WITH_TIMEOUT(!store.pending(),30000);
        QVERIFY2(store.installed(spec.id),qPrintable(store.state()["message"].toString()));
        QFile index(QDir(user).filePath("models/installed.json"));
        QVERIFY(index.open(QIODevice::ReadOnly));
        auto row=QJsonDocument::fromJson(index.readAll()).object()[spec.id].toObject();
        const QString path=QDir(user).filePath("models/"+spec.id+"/"+row["installation"].toString()+"/"+spec.filename);
        std::shared_ptr<ModelLease> lease;
        store.acquire({7,9},spec.id,[]{return true;},[&](AcquireResult r){lease=std::move(r.lease);});
        QTRY_VERIFY_WITH_TIMEOUT(lease,30000);
        QVERIFY((lease->run==core::RunKey{7,9}));
        for(auto access:{DWORD(GENERIC_WRITE),DWORD(DELETE)}) {
            HANDLE h=CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),access,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
            QVERIFY(h==INVALID_HANDLE_VALUE);
            QCOMPARE(GetLastError(),DWORD(ERROR_SHARING_VIOLATION));
        }
        QFile source(weight);
        QVERIFY(source.open(QIODevice::ReadOnly));
        char header[16];
        QCOMPARE(lease->read(header,16),16);
        QCOMPARE(QByteArray(header,16),source.read(16));
        QVERIFY(lease->rewind());
        QCOMPARE(lease->read(header,16),16);
        store.shutdown();
        QVERIFY(store.pending());
        lease.reset();
        QTRY_VERIFY(!store.pending());
    }
    // Explicit manual invocation only. Play exactly one known synthetic short clip.
    void localPlayback() {
        if(qEnvironmentVariable("MYASR_LOCAL_PLAYBACK")!="1") QSKIP("Physical playback is opt-in");
        const QString path=qEnvironmentVariable("MYASR_AUDIO_FIXTURES")+"/last-utterance.wav";
        QFile wav(path);
        QVERIFY(wav.open(QIODevice::ReadOnly));
        const auto bytes=wav.readAll();
        QCOMPARE(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex(),
                 "6c7d0d3fca3822e998b9a4ca172e484ff3425208b0916e63d646821af86be6e2");
        QTemporaryDir user;
        Stream stream;
        stream.sourcePath=qEnvironmentVariable("MYASR_BASE_MODEL");
        ModelStore models(user.path(),stream);
        struct FrameProbe final : core::Metrics {
            std::mutex mutex;
            std::optional<core::Measurement> latest;
            void record(const core::Measurement& value) override {
                if(value.kind!=core::Milestone::Frame || !value.span || !value.span->endTime) return;
                std::lock_guard lock(mutex);
                latest=value;
            }
            std::optional<core::Measurement> get() {
                std::lock_guard lock(mutex);
                return latest;
            }
        } probe;
        desktop::AppComposition app;
        app.inbox().setMetrics(probe);
        SettingsStore settings(app,user.filePath("settings.json"));
        app.setModelStore(&models);
        app.dispatch(core::Visibility{false});
        QVERIFY(app.start(false) && settings.installForm(&models));
        auto stop=qScopeGuard([&]{
            app.dispatch(core::Exit{});
            QElapsedTimer t;
            t.start();
            while((app.snapshot().outstandingOwners || models.pending()) && t.elapsed()<20000) QTest::qWait(10);
        });
        settings.load();
        QTRY_VERIFY(settings.ready() && models.ready());
        QQuickView* form=nullptr;
        for(auto* window:QGuiApplication::allWindows()) {
            auto* candidate=qobject_cast<QQuickView*>(window);
            if(candidate && candidate->rootObject() && candidate->rootObject()->objectName()=="workbench") {
                form=candidate;
                break;
            }
        }
        QVERIFY(form);
        form->show();
        QTRY_VERIFY(form->isExposed());
        auto recognition=form->rootObject()->findChild<QQuickItem*>("recognitionPage");
        QVERIFY(recognition && QMetaObject::invokeMethod(recognition,"click"));
        auto download=form->rootObject()->findChild<QQuickItem*>("downloadModel");
        QVERIFY(download && download->isEnabled());
        QTest::mouseClick(form,Qt::LeftButton,{},download->mapToScene(download->boundingRect().center()).toPoint());
        QTRY_VERIFY_WITH_TIMEOUT(models.installed("base-q5_1"),30000);
        form->hide();
        app.dispatch(core::Visibility{true});
        QTRY_VERIFY_WITH_TIMEOUT(app.snapshot().phase==core::Phase::Running,10000);
        QVERIFY(!models.canRemove("base-q5_1"));
        std::atomic_bool played{};
        std::jthread player([&]{
            played=PlaySoundW(reinterpret_cast<LPCWSTR>(bytes.constData()),nullptr,SND_MEMORY|SND_SYNC|SND_NODEFAULT);
        });
        auto displayed=[&]{
            auto frame=probe.get();
            auto line=app.snapshot().captions.main;
            return frame && line && line->turn==frame->turn && line->historyId &&
                   line->text.find("これで終わり")!=std::string::npos;
        };
        QTRY_VERIFY_WITH_TIMEOUT(displayed(),10000);
        player.join();
        QVERIFY(played);
        const auto sample=*probe.get();
        QVERIFY(sample.elapsedUs>=0);
        QCOMPARE(sample.elapsedUs,(sample.presented100ns-sample.span->endTime->qpc100ns)/10);
        qInfo()<<"WASAPI source tail to synchronized QML frame (us)"<<sample.elapsedUs
               <<"epoch"<<sample.span->epoch<<"rate"<<sample.span->sampleRate
               <<"begin"<<sample.span->beginFrame<<"end"<<sample.span->endFrame
               <<"tail100ns"<<sample.span->endTime->qpc100ns<<"frame100ns"<<sample.presented100ns
               <<"estimated"<<sample.span->endTime->estimated;
        app.dispatch(core::Visibility{false});
        QTRY_VERIFY(!app.snapshot().outstandingOwners);
        QVERIFY(!models.canRemove("base-q5_1"));
    }
    void resumeModelProtection() {
        QTemporaryDir user;
        Stream stream;
        auto spec=modelCatalog().at(1);
        spec.bytes=3;
        spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
        ModelStore models(user.path(),stream,{spec});
        desktop::AppComposition app([](const core::Effect&,core::ResultInbox&){});
        SettingsStore settings(app,user.filePath("settings.json"));
        settings.load();
        QTRY_VERIFY(settings.ready() && models.ready());
        models.install(spec.id);
        QTRY_VERIFY(models.installed(spec.id) && !models.pending());
        app.setModelStore(&models);
        QCOMPARE(app.snapshot().phase,core::Phase::Paused);
        QVERIFY(!models.canRemove(spec.id));
        app.dispatch(core::DesktopAvailable{true});
        QVERIFY(app.snapshot().run);
        const auto run=*app.snapshot().run;
        app.dispatch(core::Failed{run,core::WaitReason::Endpoint});
        for(auto owner:{core::Owner::Route,core::Owner::Endpoint}) app.dispatch(core::Released{run,owner});
        QCOMPARE(app.snapshot().wait,core::WaitReason::Endpoint);
        QVERIFY(!app.snapshot().outstandingOwners && !models.canRemove(spec.id));
        models.remove(spec.id);
        QVERIFY(models.installed(spec.id) && !models.pending());
        app.dispatch(core::Visibility{false});
        QVERIFY(!models.canRemove(spec.id));
        std::shared_ptr<ModelLease> lease;
        models.acquire(run,spec.id,[]{return true;},[&](AcquireResult result){lease=std::move(result.lease);});
        QTRY_VERIFY(lease);
        settings.submit({{"recognition.localModelId","tiny-q5_1"}},core::KeyEdit::Keep,{});
        QTRY_COMPARE(QString::fromStdString(app.snapshot().model),QStringLiteral("tiny-q5_1"));
        QVERIFY(!models.canRemove(spec.id));
        lease.reset();
        QTRY_VERIFY(models.canRemove(spec.id));
        models.remove(spec.id);
        QTRY_VERIFY(!models.installed(spec.id));
    }
    void settingsButtons() {
        QTemporaryDir user;
        Stream stream;
        auto spec=modelCatalog().at(1);
        spec.bytes=3;
        spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
        desktop::AppComposition app;
        ModelStore models(user.path(),stream,{spec});
        SettingsStore settings(app,user.filePath("settings.json"));
        QTest::failOnWarning(QRegularExpression(".*"));
        app.setModelStore(&models);
        QVERIFY(settings.installForm(&models));
        settings.load();
        QTRY_VERIFY(settings.ready() && models.ready());
        QQuickView* form=nullptr;
        for(auto* window:QGuiApplication::allWindows()) {
            auto* candidate=qobject_cast<QQuickView*>(window);
            if(candidate && candidate->rootObject() && candidate->rootObject()->objectName()=="workbench") {
                form=candidate;
                break;
            }
        }
        QVERIFY(form);
        form->show();
        QTRY_VERIFY(form->isExposed());
        auto button=[&](const char* name){return form->rootObject()->findChild<QQuickItem*>(name);};
        QVERIFY(button("recognitionPage") && QMetaObject::invokeMethod(button("recognitionPage"),"click"));
        auto download=button("downloadModel"), cancel=button("cancelModel"), remove=button("deleteModel");
        QVERIFY(download && cancel && remove);
        auto click=[&](QQuickItem* item){
            QTest::mouseClick(form,Qt::LeftButton,{},item->mapToScene(item->boundingRect().center()).toPoint());
        };
        QVERIFY(download->isEnabled() && !remove->isEnabled());
        app.dispatch(core::DesktopAvailable{true});
        QTRY_VERIFY(app.snapshot().wait==core::WaitReason::Model);
        stream.hold=true;
        click(download);
        QTRY_VERIFY(cancel->isEnabled());
        click(cancel);
        QTRY_VERIFY(!models.pending());
        QVERIFY(!models.installed(spec.id));
        stream.hold=false;
        click(download);
        QTRY_VERIFY(models.installed(spec.id));
        QTRY_VERIFY(app.snapshot().wait==core::WaitReason::Model);
        QVERIFY(!remove->isEnabled());
        settings.submit({{"recognition.route","cloudFile"}},core::KeyEdit::Keep,{});
        QTRY_COMPARE(app.snapshot().route,core::Route::CloudFile);
        QVERIFY(QMetaObject::invokeMethod(form->rootObject(),"edit",Q_ARG(QVariant,"recognition.route"),
                                          Q_ARG(QVariant,"local")));
        QTRY_VERIFY(remove->isVisible() && remove->isEnabled());
        click(remove);
        QTRY_VERIFY(!models.pending());
        QVERIFY(!models.installed(spec.id));
    }
};
int main(int argc,char** argv) {
    if(argc==3 && QByteArray(argv[1])=="--interrupt-install") {
        QCoreApplication child(argc,argv);
        Stream stream;
        auto spec=modelCatalog().front();
        spec.bytes=3;
        spec.sha256=QCryptographicHash::hash("abc",QCryptographicHash::Sha256).toHex();
        ModelStore store(child.arguments().at(2),stream,{spec},[](void* handle,QByteArrayView bytes) -> bool {
            DWORD written{};
            if(!WriteFile(handle,bytes.data(),DWORD(bytes.size()),&written,nullptr) || !FlushFileBuffers(handle))
                std::_Exit(18);
            std::_Exit(17); // Deliberately bypass all destructors while replacing an installed model.
        });
        QObject::connect(&store,&ModelStore::changed,&child,[&]{
            if(store.ready() && !store.pending()) store.install(spec.id);
        });
        return child.exec();
    }
    if(argc>1 && QByteArray(argv[1])=="realLease" && qEnvironmentVariableIsEmpty("MYASR_BASE_MODEL")) return 77;
    QGuiApplication gui(argc,argv);
    ModelTransaction test;
    return QTest::qExec(&test,argc,argv);
}
#include "ModelTransaction.moc"
