#include "resources/SettingsStore.h"
#include "resources/SettingsCodec.h"
#include "resources/ModelStore.h"
#include "desktop/DesktopViewModel.h"
#include "desktop/OcrController.h"
#include "lexicon/VocabularyIndex.h"
#include <QFile>
#include <QDir>
#include <QQuickItem>
#include <QQmlContext>
#include <QSemaphore>
#include <QScreen>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QStyleHints>
#include <QtTest>
#include <algorithm>
#include <windows.h>

using namespace myasr::core;
using namespace myasr::desktop;
using namespace myasr::resources;

class SettingsTransaction : public QObject {
    Q_OBJECT
private slots:
    void ocrSettingsAndDraftIsolation() {
        QTemporaryDir dir;
        QFile file(dir.filePath("settings.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{\"schemaVersion\":2,\"display\":{\"fontFamilies\":[\"Meiryo\"],\"fontSizePt\":23,\"foreground\":\"#AABBCC\"}}");
        file.close();
        AppComposition app;
        SettingsStore store(app,file.fileName());
        auto& controller=app.ocr();
        controller.restore(false);
        QVERIFY(store.installForm(nullptr,&controller));
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        QCOMPARE(store.values()["display.mode"].toString(),QStringLiteral("voice"));
        QCOMPARE(store.values()["ocr.fontFamilies"].toStringList(),QStringList{"Meiryo"});
        QCOMPARE(store.values()["ocr.fontSizePt"].toDouble(),23.);
        QCOMPARE(store.values()["ocr.foreground"].toString(),QStringLiteral("#AABBCC"));
        QSignalSpy saved(&store,&SettingsStore::saved);
        store.saveMode("ocr");
        store.submit({{"ocr.fontSizePt",25}},KeyEdit::Keep,{});
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(saved.count(),1);
        QCOMPARE(store.values()["display.mode"].toString(),QStringLiteral("ocr"));
        QCOMPARE(store.values()["ocr.fontSizePt"].toDouble(),25.);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto disk=QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(disk["display"].toObject()["mode"].toString(),QStringLiteral("ocr"));
        QCOMPARE(disk["ocr"].toObject()["fontSizePt"].toInt(),25);
        file.close();
        QQuickView* form=nullptr;
        for(auto* window:QGuiApplication::allWindows()) {
            auto* candidate=qobject_cast<QQuickView*>(window);
            if(candidate && candidate->rootObject() && candidate->rootObject()->objectName()=="workbench") form=candidate;
        }
        QVERIFY(form);
        auto* root=form->rootObject();
        QVERIFY(QMetaObject::invokeMethod(root,"edit",Q_ARG(QVariant,"recognition.route"),Q_ARG(QVariant,"cloudFile")));
        controller.setOcrMode(true);
        QCOMPARE(root->property("page").toInt(),5);
        QVERIFY(QMetaObject::invokeMethod(root,"edit",Q_ARG(QVariant,"ocr.foreground"),Q_ARG(QVariant,"#112233")));
        QVERIFY(QMetaObject::invokeMethod(root,"savePage"));
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(store.values()["ocr.foreground"].toString(),QStringLiteral("#112233"));
        QCOMPARE(app.snapshot().route,Route::Local);
        const auto edits=root->property("edits").toMap();
        QCOMPARE(edits.value("recognition.route").toString(),QStringLiteral("cloudFile"));
        QVERIFY(!edits.contains("ocr.foreground"));
        QVERIFY(codec::valid("display.mode","ocr"));
        QVERIFY(!codec::valid("display.mode","unexpected"));
        QVERIFY(!codec::valid("ocr.fontSizePt",73));
        QVERIFY(!codec::valid("ocr.foreground","red"));
    }
    void ocrModeFailureAndRepair() {
        QTemporaryDir dir;
        const auto path=dir.filePath("settings.json");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"schemaVersion":2,"display":{"mode":"future"}})");
        file.close();
        AppComposition app;
        SettingsStore store(app,path);
        store.load();
        QTRY_VERIFY(store.ready());
        QVERIFY(store.needsRepair());
        QVERIFY(!app.snapshot().loaded);
        store.submit({},KeyEdit::Keep,{},true);
        QTRY_VERIFY(app.snapshot().loaded && !store.needsRepair());
        const auto lock=CreateFileW(path.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,
                                    nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        QVERIFY(lock!=INVALID_HANDLE_VALUE);
        store.saveMode("ocr");
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(store.values()["display.mode"].toString(),QStringLiteral("voice"));
        QVERIFY(store.message().contains(QStringLiteral("保存失败")));
        CloseHandle(lock);
        store.saveMode("ocr");
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(store.values()["display.mode"].toString(),QStringLiteral("ocr"));
    }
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
        QCOMPARE(store.values()["display.secondaryFontSizePt"].toDouble(),14.);
        QCOMPARE(store.values()["display.lookupFontSizePt"].toDouble(),12.);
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
        store.submit({{"segmentation.cloudFile.endSilenceMs",900},{"display.theme","dark"},
                      {"display.secondaryFontSizePt",18},{"display.lookupFontSizePt",16}},KeyEdit::Keep,{});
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
        QCOMPARE(root["display"].toObject()["secondaryFontSizePt"].toInt(),18);
        QCOMPARE(root["display"].toObject()["lookupFontSizePt"].toInt(),16);
        QCOMPARE(app.snapshot().display.secondaryFontSizePt,18.);
        QCOMPARE(app.snapshot().display.lookupFontSizePt,16.);
    }
    void displayFontSizeValidation() {
        for(const auto& field:QStringList{"display.fontSizePt","display.secondaryFontSizePt","display.lookupFontSizePt"}) {
            QVERIFY(codec::valid(field,8));
            QVERIFY(codec::valid(field,72));
            QVERIFY(!codec::valid(field,7));
            QVERIFY(!codec::valid(field,73));
        }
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
        app.desktop().command(DesktopViewModel::Settings);
        QTRY_VERIFY(form->isExposed());
        const auto available = form->screen()->availableGeometry().size();
        const QSize expectedInitial(std::min(1120, std::max(1, available.width() * 9 / 10)),
                                    std::min(800, std::max(1, available.height() * 9 / 10)));
        QTRY_COMPARE(form->size(), expectedInitial);
        const auto screenshots = qEnvironmentVariable("MYASR_UI_SCREENSHOTS");
        if (!screenshots.isEmpty())
            QVERIFY(form->grabWindow().save(QDir(screenshots).filePath("workbench-initial.png")));
        const QSize manualSize = form->minimumSize();
        form->resize(manualSize);
        QTRY_COMPARE(form->size(), manualSize);
        form->close();
        QTRY_VERIFY(!form->isVisible());
        app.desktop().command(DesktopViewModel::Settings);
        QTRY_VERIFY(form->isExposed());
        QCOMPARE(form->size(), manualSize);
        form->resize(expectedInitial);
        const auto click=[&](QQuickItem* item) {
            QTest::mouseClick(form,Qt::LeftButton,{},item->mapToScene(item->boundingRect().center()).toPoint());
        };
        QVERIFY(QMetaObject::invokeMethod(root,"edit",Q_ARG(QVariant,"recognition.route"),Q_ARG(QVariant,"cloudRealtime")));
        auto sample=root->findChild<QQuickItem*>("appearanceSample");
        QVERIFY(sample);
        auto displayTab=root->findChild<QQuickItem*>("appearancePage");
        QVERIFY(displayTab);
        click(displayTab);
        QVERIFY(QMetaObject::invokeMethod(root,"edit",Q_ARG(QVariant,"display.fontSizePt"),Q_ARG(QVariant,28)));
        QTRY_COMPARE(sample->property("font").value<QFont>().pointSizeF(),28.);
        auto* secondarySample=root->findChild<QQuickItem*>("secondaryAppearanceSample");
        auto* lookupSample=root->findChild<QQuickItem*>("lookupAppearanceSample");
        QVERIFY(secondarySample && lookupSample);
        QVERIFY(QMetaObject::invokeMethod(root,"edit",Q_ARG(QVariant,"display.secondaryFontSizePt"),Q_ARG(QVariant,18)));
        QVERIFY(QMetaObject::invokeMethod(root,"edit",Q_ARG(QVariant,"display.lookupFontSizePt"),Q_ARG(QVariant,16)));
        QTRY_COMPARE(secondarySample->property("font").value<QFont>().pointSizeF(),18.);
        QTRY_COMPARE(lookupSample->property("font").value<QFont>().pointSizeF(),16.);
        QCOMPARE(sample->property("font").value<QFont>().pointSizeF(),28.);
        auto* warning = root->findChild<QQuickItem*>("contrastWarning");
        auto* restoreContrast = root->findChild<QQuickItem*>("restoreContrast");
        QVERIFY(warning && restoreContrast);
        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "display.backgroundOpacity"), Q_ARG(QVariant, 0.1)));
        QTRY_VERIFY(warning->isVisible());
        QVERIFY(QMetaObject::invokeMethod(restoreContrast, "click"));
        QTRY_VERIFY(!warning->isVisible());
        auto recognition=root->findChild<QQuickItem*>("recognitionPage");
        QVERIFY(recognition && QMetaObject::invokeMethod(recognition,"click"));
        const auto keyField = root->findChild<QQuickItem*>("cloudKey");
        auto* editKey = root->findChild<QQuickItem*>("editCloudKey");
        auto* clearKey = root->findChild<QQuickItem*>("clearCloudKey");
        QVERIFY(keyField && editKey && clearKey);
        QVERIFY(!keyField->isVisible());
        QVERIFY(QMetaObject::invokeMethod(editKey, "click"));
        QVERIFY(keyField->isVisible());
        QVERIFY(keyField->property("text").toString().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(clearKey, "click"));
        QCOMPARE(root->property("keyIntent").toString(), QStringLiteral("clear"));
        QVERIFY(QMetaObject::invokeMethod(editKey, "click"));
        QCOMPARE(root->property("keyIntent").toString(), QStringLiteral("keep"));
        for (const QString theme : {QStringLiteral("light"), QStringLiteral("dark")}) {
            QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "display.theme"), Q_ARG(QVariant, theme)));
            const bool dark = theme == "dark";
            QTRY_COMPARE(QGuiApplication::styleHints()->colorScheme(), dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
            QCOMPARE(keyField->property("placeholderTextColor").value<QColor>(), root->property("muted").value<QColor>());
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
    void workbenchAndDesktop() {
        QTemporaryDir dir;
        auto transport = myasr::net::makeWinHttpTransport();
        ModelStore models(dir.path(), *transport);
        AppComposition app([](const Effect& effect, ResultInbox& inbox) {
            if (const auto* e = std::get_if<PrepareEndpoint>(&effect))
                inbox.post(EndpointReady{e->run, {1,16000,1,SampleEncoding::SignedPcm,16,16,0,2}, "扬声器 (Realtek Audio)"});
            else if (const auto* e = std::get_if<PrepareProcessor>(&effect))
                inbox.post(ProcessorReady{e->run});
            else if (const auto* e = std::get_if<PrepareRoute>(&effect))
                inbox.post(RouteReady{e->run});
            else if (const auto* e = std::get_if<StartCapture>(&effect)) {
                inbox.initiateCaptureStart(e->run, []{});
                inbox.post(Started{e->run});
            } else if (const auto* e = std::get_if<CancelRun>(&effect)) {
                for (const auto owner : {Owner::Endpoint, Owner::Processor, Owner::Route})
                    inbox.post(Released{e->run, owner});
            }
        }, std::chrono::steady_clock::now, []{ return true; },
        [](std::string_view original, const myasr::lexicon::VocabularyIndex& index) {
            myasr::lexicon::Analysis result;
            if (const auto* entry = index.find(QStringLiteral("山"), QStringLiteral("ヤマ"))) {
                const auto text = QString::fromUtf8(original.data(), qsizetype(original.size()));
                for (auto pos = text.indexOf(QChar(u'山')); pos >= 0; pos = text.indexOf(QChar(u'山'), pos + 1))
                    result.spans.push_back({std::uint32_t(pos), std::uint32_t(pos + 1), entry->id});
            }
            return result;
        });
        QVERIFY(app.start(false));
        SettingsStore store(app, dir.filePath("settings.json"));
        QVERIFY(store.installForm(&models));
        store.load();
        QTRY_VERIFY(store.ready());
        app.dispatch(DesktopAvailable{true});
        QTRY_COMPARE(app.snapshot().phase, Phase::Running);
        unsigned sequence = 0;
        for (const auto* text : {"森の中は、とても静かです。", "小鳥の声が聞こえてきます。",
                                "朝の空気は澄んでいます。", "風がゆっくりと雲を運んでいます。",
                                "山の向こうに、朝の光が見える。"}) {
            const TurnKey turn{*app.snapshot().run, ++sequence};
            QVERIFY(app.inbox().publish(Open{turn, {1,16000,sequence}, "ja"}));
            QVERIFY(app.inbox().publish(Final{turn, {1,16000,sequence,sequence+1}, text}));
        }
        QTRY_COMPARE(app.desktop().view()["history"].toList().size(), 5);
        app.desktop().command(DesktopViewModel::Settings);
        QQuickView* form = nullptr;
        for (auto* window : QGuiApplication::allWindows()) {
            auto* view = qobject_cast<QQuickView*>(window);
            if (view && view->rootObject() && view->rootObject()->objectName() == "workbench")
                form = view;
        }
        QVERIFY(form);
        QTRY_VERIFY(form->isExposed());
        auto* root = form->rootObject();
        const auto screenshots = qEnvironmentVariable("MYASR_UI_SCREENSHOTS");
        const auto capture = [&](QQuickView& window, const QString& name) {
            if (screenshots.isEmpty()) return;
            QTest::qWait(120);
            QVERIFY(window.grabWindow().save(QDir(screenshots).filePath(name + ".png")));
        };
        const QStringList tabs{"livePage", "historyPage", "recognitionPage", "appearancePage", "dictionaryPage"};
        const QStringList names{"live", "history", "recognition", "display", "dict"};
        for (const QString theme : {QStringLiteral("light"), QStringLiteral("dark")}) {
            store.submit({{"display.theme", theme}}, KeyEdit::Keep, {});
            QTRY_COMPARE(store.pending(), 0);
            QTRY_COMPARE(root->property("dark").toBool(), theme == "dark");
            form->resize(980, 680);
            QTRY_COMPARE(root->size(), QSizeF(980, 680));
            auto* save = root->findChild<QQuickItem*>("saveSettings");
            QVERIFY(save && !save->isEnabled());
            for (int i = 0; i < tabs.size(); ++i) {
                auto* tab = root->findChild<QQuickItem*>(tabs[i]);
                QVERIFY(tab && QMetaObject::invokeMethod(tab, "click"));
                QCOMPARE(root->property("page").toInt(), i);
                if (tabs[i] == "dictionaryPage") {
                    auto* reading = root->findChild<QQuickItem*>("sampleReadingAndPos");
                    auto* badge = root->findChild<QQuickItem*>("sampleLevelBadge");
                    QVERIFY(reading && badge);
                    QTRY_COMPARE(reading->property("text").toString(), QStringLiteral("ひかり  ·  名詞"));
                    QVERIFY(reading->isVisible());
                    QVERIFY(!badge->isVisible());
                }
                capture(*form, names[i] + "-" + theme);
                if (i == 2 && !screenshots.isEmpty()) {
                    for (const QString route : {QStringLiteral("cloudFile"), QStringLiteral("cloudRealtime")}) {
                        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "recognition.route"), Q_ARG(QVariant, route)));
                        capture(*form, route + "-" + theme);
                    }
                    QVERIFY(QMetaObject::invokeMethod(root, "reset"));
                }
            }
            auto* live = root->findChild<QQuickItem*>("livePage");
            QVERIFY(QMetaObject::invokeMethod(live, "click"));
            auto* desktopView = root->findChild<QQuickItem*>("desktopView");
            QVERIFY(desktopView && QMetaObject::invokeMethod(desktopView, "click"));
            QTRY_COMPARE(form->visibility(), QWindow::Minimized);
            QTRY_VERIFY(app.overlay().isExposed());
            capture(app.overlay(), "desktop-" + theme);
            app.desktop().command(DesktopViewModel::Settings);
            QTRY_COMPARE(form->visibility(), QWindow::Windowed);
            QTRY_VERIFY(form->isExposed());
        }
        auto* resize = root->findChild<QQuickItem*>("resizeHandle");
        QVERIFY(resize);
        auto* preview = resize->parentItem();
        auto* move = preview->findChild<QQuickItem*>("previewMoveHandle");
        QVERIFY(move);
        QTest::mouseMove(form, preview->mapToScene(preview->boundingRect().center()).toPoint());
        QTRY_VERIFY(move->isVisible());
        const auto drag = [&](QQuickItem* handle, QPoint distance) {
            const QPoint start = handle->mapToScene(handle->boundingRect().center()).toPoint();
            QTest::mousePress(form, Qt::LeftButton, {}, start);
            QTest::mouseMove(form, start + distance);
            QTest::mouseRelease(form, Qt::LeftButton, {}, start + distance);
        };
        const qreal oldY = preview->y();
        drag(move, {0, -25});
        QTRY_VERIFY(preview->y() < oldY - 15);
        const qreal oldWidth = preview->width();
        drag(resize, {-40, 0});
        QTRY_VERIFY(preview->width() < oldWidth - 30);

        const TurnKey lookupTurn{*app.snapshot().run, ++sequence};
        QVERIFY(app.inbox().publish(Open{lookupTurn, {1,16000,sequence}, "ja"}));
        QVERIFY(app.inbox().publish(Final{lookupTurn, {1,16000,sequence,sequence+1}, "山\r\n山"}));
        const auto original = QStringLiteral("山\r\n山");
        QTRY_VERIFY(!app.desktop().wordAt(false, original, 3).isEmpty());
        auto* text = preview->findChild<QQuickItem*>("mainText");
        auto* live = root->findChild<QQuickItem*>("livePage");
        QVERIFY(text && live);
        live->forceActiveFocus(Qt::TabFocusReason);
        for (int i = 0; i < 30 && !text->hasActiveFocus(); ++i)
            QTest::keyClick(form, Qt::Key_Tab);
        QTRY_VERIFY(text->hasActiveFocus());
        QVERIFY(text->setProperty("cursorPosition", 0));
        QTRY_COMPARE(preview->property("previewWordTip").toMap().value("begin16", -1).toInt(), 0);
        QTest::keyClick(form, Qt::Key_Right);
        QTest::keyClick(form, Qt::Key_Right);
        QTRY_COMPARE(preview->property("previewWordTip").toMap().value("begin16", -1).toInt(), 3);
        QTest::keyClick(form, Qt::Key_Escape);
        QTRY_VERIFY(preview->property("previewWordTip").toMap().isEmpty());
        const auto firstWord = text->mapToScene(QPointF(6, text->height() / 4)).toPoint();
        QTest::mouseClick(form, Qt::LeftButton, {}, firstWord);
        QTRY_COMPARE(preview->property("previewWordTip").toMap().value("begin16", -1).toInt(), 0);

        form->resize(480, 480);
        QTRY_COMPARE(root->width(), 480.);
        for (int i = 0; i < tabs.size(); ++i) {
            auto* tab = root->findChild<QQuickItem*>(tabs[i]);
            QVERIFY(tab && QMetaObject::invokeMethod(tab, "click"));
            capture(*form, names[i] + "-compact");
        }

        store.submit({{"recognition.route", "cloudRealtime"}}, KeyEdit::Set, "fixture");
        QTRY_COMPARE(app.snapshot().route, Route::CloudRealtime);
        auto* recognition = root->findChild<QQuickItem*>("recognitionPage");
        auto* retry = root->findChild<QQuickItem*>("retryRecognition");
        auto* save = root->findChild<QQuickItem*>("saveSettings");
        QVERIFY(recognition && retry && save && QMetaObject::invokeMethod(recognition, "click"));
        for (int attempt = 0; attempt <= 3; ++attempt) {
            QTRY_COMPARE(app.snapshot().phase, Phase::Running);
            QVERIFY(!retry->isVisible());
            app.dispatch(Failed{*app.snapshot().run, WaitReason::Network});
            QTRY_COMPARE(app.snapshot().outstandingOwners, size_t(0));
            if (attempt < 3) {
                QVERIFY(!retry->isVisible());
                app.dispatch(ConditionChanged{WaitReason::Network});
            }
        }
        QCOMPARE(app.snapshot().wait, WaitReason::CloudRetryExhausted);
        QTRY_VERIFY(retry->isVisible() && retry->isEnabled());
        QVERIFY(!save->isEnabled());
        auto* appearance = root->findChild<QQuickItem*>("appearancePage");
        QVERIFY(appearance && QMetaObject::invokeMethod(appearance,"click"));
        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "display.historyLimit"), Q_ARG(QVariant, 17)));
        QVERIFY(save->isEnabled() && QMetaObject::invokeMethod(save, "click"));
        QTRY_COMPARE(app.snapshot().display.historyLimit, 17u);
        QVERIFY(QMetaObject::invokeMethod(recognition,"click"));
        QTRY_VERIFY(!save->isEnabled() && retry->isEnabled());
        QCOMPARE(app.snapshot().wait, WaitReason::CloudRetryExhausted);

        const auto savedRevision = app.snapshot().revision;
        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "display.historyLimit"), Q_ARG(QVariant, 23)));
        QVERIFY(QMetaObject::invokeMethod(retry, "click"));
        QTRY_COMPARE(app.snapshot().phase, Phase::Running);
        QVERIFY(!retry->isVisible());
        QCOMPARE(app.snapshot().revision, savedRevision);
        QCOMPARE(app.snapshot().display.historyLimit, 17u);
        QVERIFY(root->property("hasChanges").toBool());
        QVERIFY(QMetaObject::invokeMethod(appearance,"click"));
        QVERIFY(save->isEnabled());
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
