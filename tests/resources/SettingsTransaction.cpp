#include "resources/SettingsStore.h"
#include <QFile>
#include <QQuickItem>
#include <QSemaphore>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>
#include <windows.h>

using namespace myasr::core;
using namespace myasr::desktop;
using namespace myasr::resources;

class SettingsTransaction : public QObject {
    Q_OBJECT
private slots:
    void repairAndMerge() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("settings.json");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray invalid = R"({"schemaVersion":2,"cloud":{"apiKey":"obsolete"}})";
        file.write(invalid);
        file.close();
        AppComposition app;
        SettingsStore store(app,path);
        store.load();
        QTRY_VERIFY(store.ready());
        QVERIFY(store.needsRepair());
        QVERIFY(!app.snapshot().loaded);
        store.saveGeometry({"screen",3,4,500});
        QCOMPARE(store.pending(),0);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(),invalid);
        file.close();
        app.dispatch(Visibility{false});
        store.submit({{"recognition.route","cloudRealtime"}},KeyEdit::Set,"fresh",true);
        store.saveGeometry({"early",1,2,300});
        QTRY_COMPARE(app.snapshot().revision,1ULL);
        QVERIFY(app.snapshot().hasCredential);
        QCOMPARE(app.snapshot().phase,Phase::Paused);
        store.saveGeometry({"screen",3,4,500});
        store.submit({{"display.historyLimit",23}},KeyEdit::Keep,{});
        QTRY_COMPARE(app.snapshot().revision,3ULL);
        QCOMPARE(app.snapshot().display.geometry->widthDip,500.);
        AppComposition restart;
        SettingsStore read(restart,path);
        read.load();
        QTRY_VERIFY(restart.snapshot().loaded);
        QCOMPARE(restart.snapshot().display.historyLimit,23u);
        QCOMPARE(restart.snapshot().saved->route,Route::CloudRealtime);
        QVERIFY(restart.snapshot().hasCredential);
    }
    void staleSetAndExit() {
        QTemporaryDir dir;
        QSemaphore entered,release;
        int publications=0;
        const auto path=dir.filePath("settings.json");
        AppComposition app;
        SettingsStore store(app,path,true,[&](quint64 id,const QString&,QString&)->std::optional<DictionaryCandidate>{
            entered.release();
            if(!release.tryAcquire(1,5000)) return std::nullopt;
            return DictionaryCandidate{{id},[&]{++publications;}};
        });
        store.load();
        QTRY_VERIFY(store.ready());
        store.submit({{"dictionary.csvPath",dir.filePath("words.csv")}},KeyEdit::Set,"stale");
        QVERIFY(entered.tryAcquire(1,2000));
        store.submit({},KeyEdit::Clear,{});
        QCOMPARE(store.pending(),2);
        release.release();
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(publications,1);
        QVERIFY(!app.snapshot().hasCredential);
        store.submit({{"dictionary.csvPath",QVariant{}}},KeyEdit::Set,"new");
        QVERIFY(entered.tryAcquire(1,2000));
        app.dispatch(Exit{});
        QCOMPARE(store.pending(),1);
        release.release();
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(publications,1);
        QCOMPARE(app.snapshot().phase,Phase::Exiting);
        AppComposition restart;
        SettingsStore read(restart,path);
        read.load();
        QTRY_VERIFY(restart.snapshot().loaded);
        QVERIFY(restart.snapshot().hasCredential);
    }
    void formAndCompatibility() {
        QTemporaryDir dir;
        const auto path=dir.filePath("settings.json");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"extra":4,"recognition":{"future":5},"cloud":{"apiKey":"fixture"},"display":{"backgroundOpacity":9,"historyLimit":14}})");
        file.close();
        AppComposition app;
        SettingsStore store(app,path);
        QTest::failOnWarning(QRegularExpression(".*"));
        QVERIFY(store.installForm());
        store.load();
        QTRY_VERIFY(store.ready());
        QVERIFY(!store.needsRepair());
        QCOMPARE(app.snapshot().display.backgroundOpacity,0.78);
        QCOMPARE(app.snapshot().display.historyLimit,14u);
        QVERIFY(store.hasKey());
        QVERIFY(!QJsonDocument::fromVariant(store.values()).toJson().contains("fixture"));
        QQuickView* form=nullptr;
        for(auto window:QGuiApplication::allWindows())
            if(window->title()==QStringLiteral("MyASR 设置")) form=qobject_cast<QQuickView*>(window);
        QVERIFY(form);
        auto root=form->rootObject();
        QVERIFY(root);
        QVERIFY(QMetaObject::invokeMethod(root,"edit",Q_ARG(QVariant,"display.historyLimit"),Q_ARG(QVariant,20)));
        auto save=root->findChild<QObject*>("saveSettings");
        QVERIFY(save && save->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(save,"clicked"));
        QTRY_COMPARE(store.pending(),0);
        QVERIFY(file.open(QIODevice::ReadOnly));
        auto json=QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(json["extra"].toInt(),4);
        QCOMPARE(json["recognition"].toObject()["future"].toInt(),5);
        QCOMPARE(json["cloud"].toObject()["apiKey"].toString(),"fixture");
    }
    void runningClear() {
        QTemporaryDir dir;
        const auto path=dir.filePath("settings.json");
        int sends=0;
        AppComposition app([&](const Effect& e,ResultInbox& inbox){
            if(auto p=std::get_if<PrepareRoute>(&e)) inbox.post(RouteReady{p->run});
            if(auto p=std::get_if<PrepareEndpoint>(&e))
                inbox.post(EndpointReady{p->run,{1,16000,1,SampleEncoding::SignedPcm,16,16,0,2}});
            if(auto p=std::get_if<PrepareProcessor>(&e)) inbox.post(ProcessorReady{p->run});
            if(auto p=std::get_if<StartCapture>(&e)) {
                inbox.initiateCaptureStart(p->run,[]{});
                inbox.post(Started{p->run});
            }
            if(auto p=std::get_if<CancelRun>(&e))
                for(auto owner:{Owner::Endpoint,Owner::Processor,Owner::Route}) inbox.post(Released{p->run,owner});
        });
        SettingsStore store(app,path);
        store.load();
        QTRY_VERIFY(store.ready());
        store.submit({{"recognition.route","cloudRealtime"}},KeyEdit::Set,"fake");
        QTRY_COMPARE(store.pending(),0);
        app.dispatch(DesktopAvailable{true});
        QTRY_COMPARE(app.snapshot().phase,Phase::Running);
        const auto run=*app.snapshot().run;
        QVERIFY(app.inbox().initiateAudio(run,[&]{++sends;}));
        store.submit({{"recognition.localModelId","tiny-q5_1"},{"display.fontSizePt",22}},KeyEdit::Keep,{});
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(*app.snapshot().run,run);
        store.submit({},KeyEdit::Clear,{});
        QVERIFY(!app.inbox().initiateAudio(run,[&]{++sends;}));
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(sends,1);
        QCOMPARE(app.snapshot().wait,WaitReason::Credentials);
        QVERIFY(store.message().contains(QStringLiteral("已保存，等待就绪")));
    }

    void failedReadAndValidation() {
        QTemporaryDir dir;
        const auto path=dir.filePath("settings.json");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("broken");
        file.close();
        auto lock=CreateFileW(path.toStdWString().c_str(),GENERIC_READ,0,
                              nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        QVERIFY(lock!=INVALID_HANDLE_VALUE);
        AppComposition app;
        SettingsStore store(app,path);
        app.dispatch(DesktopAvailable{true});
        store.load();
        QTRY_VERIFY(store.ready());
        QVERIFY(store.needsRepair());
        QVERIFY(!app.snapshot().loaded && !app.snapshot().run);
        store.submit({},KeyEdit::Keep,{});
        QCOMPARE(store.pending(),0);
        store.submit({},KeyEdit::Keep,{},true);
        QTRY_COMPARE(store.pending(),0);
        QVERIFY(store.needsRepair());
        QVERIFY(!app.snapshot().loaded);
        CloseHandle(lock);
        AppComposition corrupt;
        SettingsStore repair(corrupt,path);
        repair.load();
        QTRY_VERIFY(repair.ready());
        QVERIFY(repair.needsRepair());
        QVERIFY(!corrupt.snapshot().loaded);
        repair.submit({},KeyEdit::Keep,{},true);
        QTRY_COMPARE(corrupt.snapshot().revision,1ULL);
        repair.submit({},KeyEdit::Set,"bad\r\nkey");
        QTRY_COMPARE(repair.pending(),0);
        QVERIFY(!repair.hasKey());
        repair.submit({{"dictionary.csvPath",dir.filePath("missing.csv")}},KeyEdit::Keep,{});
        QTRY_COMPARE(repair.pending(),0);
        QCOMPARE(corrupt.snapshot().revision,1ULL);
        QVERIFY(!corrupt.snapshot().saved->dictionaryPath);
    }
    void failedClear() {
        QTemporaryDir dir;
        const auto path=dir.filePath("settings.json");
        AppComposition app;
        SettingsStore store(app,path);
        store.load();
        QTRY_VERIFY(app.snapshot().loaded);
        store.submit({{"recognition.route","cloudFile"}},KeyEdit::Set,"first");
        QTRY_COMPARE(app.snapshot().revision,1ULL);
        auto lock=CreateFileW(path.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,
                              nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        QVERIFY(lock!=INVALID_HANDLE_VALUE);
        store.submit({{"recognition.route","local"}},KeyEdit::Clear,{});
        QVERIFY(!app.snapshot().hasCredential);
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(app.snapshot().revision,1ULL);
        QCOMPARE(app.snapshot().saved->route,Route::CloudFile);
        QVERIFY(store.message().contains(QStringLiteral("磁盘")));
        CloseHandle(lock);
        QFile oldFile(path);
        QVERIFY(oldFile.open(QIODevice::ReadOnly));
        const auto prior=QJsonDocument::fromJson(oldFile.readAll()).object();
        QCOMPARE(prior["recognition"].toObject()["route"].toString(),"cloudFile");
        QVERIFY(prior["cloud"].toObject()["apiKey"].toString()=="first");
        oldFile.close();
        store.saveGeometry({"screen",1,2,400});
        QTRY_COMPARE(app.snapshot().revision,2ULL);
        AppComposition restart;
        SettingsStore read(restart,path);
        read.load();
        QTRY_VERIFY(restart.snapshot().loaded);
        QVERIFY(!restart.snapshot().hasCredential);
    }
};
QTEST_MAIN(SettingsTransaction)
#include "SettingsTransaction.moc"
