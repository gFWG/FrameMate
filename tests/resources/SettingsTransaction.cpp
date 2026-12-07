#include "resources/SettingsStore.h"
#include "desktop/DesktopViewModel.h"
#include <QFile>
#include <QDir>
#include <QQuickItem>
#include <QQmlContext>
#include <QSemaphore>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QStyleHints>
#include <QtTest>
#include <windows.h>

using namespace myasr::core;
using namespace myasr::desktop;
using namespace myasr::resources;

class SettingsTransaction : public QObject {
    Q_OBJECT
private slots:
    void segmentationMigrationAndExtensions() {
        QTemporaryDir dir;
        QFile file(dir.filePath("settings.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray old=R"({"schemaVersion":1,"segmentation":{"vadEnabled":false,"endSilenceMs":750,"fixedWindowMs":4000,"extension":"keep"},"extra":{"x":1}})";
        file.write(old);
        file.close();
        AppComposition app;
        SettingsStore store(app,file.fileName());
        store.load();
        QTRY_VERIFY(store.ready());
        QVERIFY(!store.needsRepair());
        for(const auto& route:QStringList{"local","cloudFile","cloudRealtime"}) {
            const auto prefix="segmentation."+route+".";
            QCOMPARE(store.values()[prefix+"vadEnabled"].toBool(),false);
            QCOMPARE(store.values()[prefix+"endSilenceMs"].toInt(),750);
            QCOMPARE(store.values()[prefix+"fixedWindowMs"].toInt(),4000);
        }
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(),old);
        file.close();
        const auto lock=CreateFileW(file.fileName().toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,
                                    nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        QVERIFY(lock!=INVALID_HANDLE_VALUE);
        store.submit({{"segmentation.cloudFile.endSilenceMs",900}},KeyEdit::Keep,{});
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(app.snapshot().revision,0ULL);
        CloseHandle(lock);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(),old);
        file.close();
        store.submit({{"segmentation.cloudFile.endSilenceMs",900},{"display.theme","dark"}},KeyEdit::Keep,{});
        QTRY_COMPARE(app.snapshot().revision,1ULL);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto root=QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(root["schemaVersion"].toInt(),2);
        const auto segmentation=root["segmentation"].toObject();
        QCOMPARE(segmentation["extension"].toString(),QString("keep"));
        QVERIFY(!segmentation.contains("vadEnabled"));
        QCOMPARE(segmentation["local"].toObject()["endSilenceMs"].toInt(),750);
        QCOMPARE(segmentation["cloudFile"].toObject()["endSilenceMs"].toInt(),900);
        QCOMPARE(segmentation["cloudRealtime"].toObject()["fixedWindowMs"].toInt(),4000);
        QCOMPARE(root["extra"].toObject()["x"].toInt(),1);
        QCOMPARE(root["display"].toObject()["theme"].toString(),QString("dark"));
    }
    void segmentationRepairAndNestedExtensions() {
        QTemporaryDir dir;
        QFile file(dir.filePath("settings.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"schemaVersion":2,"segmentation":{"local":{"vadEnabled":true,"endSilenceMs":1,"extension":42},"cloudFile":{"fixedWindowMs":5000}},"display":{"theme":"invalid"}})");
        file.close();
        AppComposition app;
        SettingsStore store(app,file.fileName());
        store.load();
        QTRY_VERIFY(store.ready());
        QVERIFY(store.needsRepair());
        QCOMPARE(store.values()["segmentation.local.endSilenceMs"].toInt(),300);
        QCOMPARE(store.values()["display.theme"].toString(),QString("system"));
        store.submit({},KeyEdit::Keep,{},true);
        QTRY_COMPARE(app.snapshot().revision,1ULL);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto segmentation=QJsonDocument::fromJson(file.readAll()).object()["segmentation"].toObject();
        QCOMPARE(segmentation["local"].toObject()["extension"].toInt(),42);
        QCOMPARE(segmentation["cloudFile"].toObject()["fixedWindowMs"].toInt(),5000);
    }
    void bearerValidation() {
        QTemporaryDir dir;
        const auto path=dir.filePath("settings.json");
        AppComposition app;
        SettingsStore store(app,path);
        store.load();
        QTRY_VERIFY(store.ready());
        for (const auto& key : {QStringLiteral("with space"), QStringLiteral("日本語"),
                                QStringLiteral("bad\nkey"), QString(QChar(0x7f)), QString{}}) {
            store.submit({},KeyEdit::Set,key);
            QTRY_COMPARE(store.pending(),0);
            QVERIFY(!store.hasKey());
            QVERIFY(store.message().contains(QStringLiteral("ASCII")));
        }
        store.submit({},KeyEdit::Set,"valid-._~+/=");
        QTRY_COMPARE(store.pending(),0);
        QVERIFY(store.hasKey());
        store.submit({},KeyEdit::Clear,{});
        QTRY_COMPARE(store.pending(),0);
        QVERIFY(!store.hasKey());

        QFile file(dir.filePath("legacy.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"schemaVersion":1,"cloud":{"apiKey":"invalid key"}})");
        file.close();
        AppComposition legacyApp;
        SettingsStore legacy(legacyApp,file.fileName());
        legacy.load();
        QTRY_VERIFY(legacy.ready());
        QVERIFY(legacy.needsRepair());
        QVERIFY(!legacy.hasKey());
        QVERIFY(!legacyApp.snapshot().loaded);
        QVERIFY(!legacy.message().contains("invalid key"));
        legacy.submit({},KeyEdit::Keep,{},true);
        QTRY_COMPARE(legacyApp.snapshot().revision,1ULL);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(QJsonDocument::fromJson(file.readAll()).object()["cloud"].toObject()["apiKey"].toString().isEmpty());
    }
    void repairAndMerge() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("settings.json");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray invalid = R"({"schemaVersion":42,"cloud":{"apiKey":"obsolete"}})";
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
    void repairKeepsValidatedCredential() {
        QTemporaryDir dir;
        QFile file(dir.filePath("settings.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"schemaVersion":1,"recognition":{"route":"cloudFile","language":"bogus"},"cloud":{"apiKey":"valid"}})");
        file.close();
        int preparations=0;
        AppComposition app([&](const Effect& e, ResultInbox&){
            if(std::holds_alternative<PrepareRoute>(e)) ++preparations;
        });
        app.dispatch(DesktopAvailable{true});
        SettingsStore store(app,file.fileName());
        store.load();
        QTRY_VERIFY(store.needsRepair());
        QVERIFY(!app.snapshot().loaded);
        QCOMPARE(preparations,0);
        QVERIFY(!QJsonDocument::fromVariant(store.values()).toJson().contains("valid"));
        store.submit({},KeyEdit::Keep,{},true);
        QTRY_COMPARE(app.snapshot().revision,1ULL);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(QJsonDocument::fromJson(file.readAll()).object()["cloud"].toObject()["apiKey"].toString()=="valid");
        QVERIFY(app.snapshot().hasCredential);
        QCOMPARE(preparations,1);
    }
    void failedRepairClearKeepsWatermark() {
        QTemporaryDir dir;
        QFile file(dir.filePath("settings.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"recognition":{"language":"bogus"},"cloud":{"apiKey":"valid"}})");
        file.close();
        AppComposition app;
        SettingsStore store(app,file.fileName());
        store.load();
        QTRY_VERIFY(store.needsRepair());
        QVERIFY(store.hasKey());
        auto lock=CreateFileW(file.fileName().toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,
                              nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        QVERIFY(lock!=INVALID_HANDLE_VALUE);
        store.submit({},KeyEdit::Clear,{},true);
        QVERIFY(!store.hasKey());
        QTRY_COMPARE(store.pending(),0);
        QVERIFY(store.needsRepair() && !app.snapshot().loaded);
        CloseHandle(lock);
        store.submit({},KeyEdit::Keep,{},true);
        QTRY_COMPARE(app.snapshot().revision,1ULL);
        QVERIFY(!store.hasKey());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(QJsonDocument::fromJson(file.readAll()).object()["cloud"].toObject()["apiKey"].toString().isEmpty());
    }
    void repairVisibleOnDesktop() {
        QTemporaryDir dir;
        QFile file(dir.filePath("settings.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"schemaVersion":42,"cloud":{"apiKey":"private-fixture"}})");
        file.close();
        AppComposition app({},std::chrono::steady_clock::now,[]{return true;});
        QVERIFY(app.start(false));
        SettingsStore store(app,file.fileName());
        store.load();
        QTRY_VERIFY(store.needsRepair());
        auto model=app.overlay().rootContext()->contextProperty("desktop").value<QObject*>();
        QVERIFY(model);
        const auto trayStatus=[&]{return model->property("view").toMap()["status"].toString();};
        QVERIFY(trayStatus().contains(QStringLiteral("修复")));
        QVERIFY(!trayStatus().contains("private-fixture"));
        auto* textItem=app.overlay().rootObject()->findChild<QObject*>("overlayStatus");
        QVERIFY(textItem);
        QCOMPARE(textItem->property("text").toString(),QStringLiteral("修复设置"));
        QVERIFY(!app.snapshot().loaded && !app.snapshot().run);
        app.dispatch(Visibility{false});
        store.submit({},KeyEdit::Keep,{},true);
        QTRY_COMPARE(app.snapshot().revision,1ULL);
        QVERIFY(!trayStatus().contains(QStringLiteral("修复")));
        QVERIFY(!textItem->property("text").toString().contains(QStringLiteral("修复")));
    }

    void staleSetAndExit() {
        QTemporaryDir dir;
        QSemaphore entered,release;
        int publications=0;
        const auto path=dir.filePath("settings.json");
        AppComposition app;
        SettingsStore store(app,path,true,[&](quint64 id,const QString&,QString&)->std::optional<DictionaryCandidate>{
            if(!id) return std::nullopt;
            entered.release();
            if(!release.tryAcquire(1,5000)) return std::nullopt;
            return DictionaryCandidate{{id},[&]{++publications;}};
        });
        store.load();
        QTRY_VERIFY(store.ready());
        QTRY_COMPARE(store.pending(),0);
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
        QCOMPARE(app.snapshot().display.backgroundOpacity,0.92);
        QCOMPARE(app.snapshot().display.historyLimit,14u);
        QVERIFY(store.hasKey());
        QVERIFY(!QJsonDocument::fromVariant(store.values()).toJson().contains("fixture"));
        QQuickView* form=nullptr;
        for(auto* window:QGuiApplication::allWindows()) {
            auto* candidate=qobject_cast<QQuickView*>(window);
            if(candidate && candidate->rootObject() && candidate->rootObject()->objectName()=="workbench") {
                form=candidate;
                break;
            }
        }
        QVERIFY(form);
        auto root=form->rootObject();
        QVERIFY(root);
        form->show();
        QTRY_VERIFY(form->isExposed());
        const auto byText=[&](const QString& text)->QQuickItem* {
            for(auto item:root->findChildren<QQuickItem*>())
                if(item->property("text").toString()==text) return item;
            return nullptr;
        };
        const auto click=[&](QQuickItem* item) {
            QTest::mouseClick(form,Qt::LeftButton,{},item->mapToScene(item->boundingRect().center()).toPoint());
        };
        QVERIFY(QMetaObject::invokeMethod(root,"edit",Q_ARG(QVariant,"recognition.route"),Q_ARG(QVariant,"cloudRealtime")));
        auto sample=byText(QStringLiteral("字幕の表示サンプル"));
        QVERIFY(sample);
        auto displayTab=root->findChild<QQuickItem*>("appearancePage");
        QVERIFY(displayTab);
        click(displayTab);
        QVERIFY(QMetaObject::invokeMethod(root,"edit",Q_ARG(QVariant,"display.fontSizePt"),Q_ARG(QVariant,28)));
        QTRY_COMPARE(sample->property("font").value<QFont>().pointSizeF(),28.);
        auto recognition=root->findChild<QQuickItem*>("recognitionPage");
        QVERIFY(recognition && QMetaObject::invokeMethod(recognition,"click"));
        const auto keyField = root->findChild<QQuickItem*>("cloudKey");
        QVERIFY(keyField);
        const auto screenshots = qEnvironmentVariable("MYASR_UI_SCREENSHOTS");
        for (const QString theme : {QStringLiteral("light"), QStringLiteral("dark")}) {
            QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "display.theme"), Q_ARG(QVariant, theme)));
            const bool dark = theme == "dark";
            QTRY_COMPARE(QGuiApplication::styleHints()->colorScheme(), dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
            QCOMPARE(keyField->property("placeholderTextColor").value<QColor>(), root->property("muted").value<QColor>());
            if (!screenshots.isEmpty()) {
                const QDir dir(screenshots);
                QVERIFY(form->grabWindow().save(dir.filePath("workbench-" + theme + ".png")));
                root->setProperty("page", 0);
                QVERIFY(form->grabWindow().save(dir.filePath("workbench-live-" + theme + ".png")));
                root->setProperty("page", 2);
            }
        }
        bool warningVisible=false;
        for(auto item:root->findChildren<QQuickItem*>()) {
            const auto text=item->property("text").toString();
            if(item->isVisible() && text.contains("OpenAI") && text.contains(QStringLiteral("静音帧"))
                && text.contains(QStringLiteral("可能产生费用"))) warningVisible=true;
        }
        QVERIFY(warningVisible);
        form->close();
        QTRY_VERIFY(!form->isVisible());
        QCOMPARE(sample->property("font").value<QFont>().pointSizeF(),20.);
        QCOMPARE(app.snapshot().revision,0ULL);
        form->show();
        QTRY_VERIFY(form->isExposed());
        click(displayTab);

        QVERIFY(QMetaObject::invokeMethod(root,"edit",Q_ARG(QVariant,"display.historyLimit"),Q_ARG(QVariant,20)));
        auto save=root->findChild<QQuickItem*>("saveSettings");
        QVERIFY(save && save->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(save,"click"));
        QTRY_COMPARE(app.snapshot().revision,1ULL);
        QCOMPARE(app.snapshot().display.historyLimit,20u);
        QTRY_COMPARE(store.pending(),0);
        QVERIFY(file.open(QIODevice::ReadOnly));
        auto json=QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(json["display"].toObject()["historyLimit"].toInt(),20);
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
