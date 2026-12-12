#include "resources/SettingsStore.h"
#include "resources/SettingsCodec.h"
#include "resources/ModelStore.h"
#include "desktop/DesktopViewModel.h"
#include "desktop/OcrController.h"
#include "lexicon/VocabularyIndex.h"
#include <QFile>
#include <QFontDatabase>
#include <QDir>
#include <QQuickItem>
#include <QScopeGuard>
#include <QQmlContext>
#include <QSemaphore>
#include <QScreen>
#include <QJsonDocument>
#include <QInputMethodEvent>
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
    void ocrSettingsAndSharedDraft() {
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
        QVERIFY(QMetaObject::invokeMethod(root,"saveAll"));
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(store.values()["ocr.foreground"].toString(),QStringLiteral("#112233"));
        QCOMPARE(app.snapshot().route,Route::CloudFile);
        QCOMPARE(saved.count(),2);
        QVERIFY(!root->property("hasChanges").toBool());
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
    void textStyleValidationAndPersistence() {
        for(const auto& prefix:QStringList{"display.","ocr."}) {
            for(const auto weight:{400,500,600,700}) QVERIFY(codec::valid(prefix+"fontWeight",weight));
            QVERIFY(!codec::valid(prefix+"fontWeight",450));
            QVERIFY(!codec::valid(prefix+"fontWeight",800));
            QVERIFY(codec::valid(prefix+"letterSpacing",-1));
            QVERIFY(codec::valid(prefix+"letterSpacing",5));
            QVERIFY(!codec::valid(prefix+"letterSpacing",-1.1));
            QVERIFY(!codec::valid(prefix+"letterSpacing",5.1));
            QVERIFY(codec::valid(prefix+"outlineWidth",3));
            QVERIFY(!codec::valid(prefix+"outlineWidth",-0.1));
            QVERIFY(!codec::valid(prefix+"outlineWidth",3.1));
            QVERIFY(codec::valid(prefix+"shadow",true));
            QVERIFY(!codec::valid(prefix+"shadow",1));
        }
        QVERIFY(codec::valid("display.lookupUnderline",false));
        QVERIFY(!codec::valid("display.lookupUnderline","false"));
        QTemporaryDir dir;
        const auto path=dir.filePath("settings.json");
        {
            AppComposition app;
            SettingsStore store(app,path);
            store.load();
            QTRY_VERIFY(store.ready() && app.snapshot().loaded);
            QCOMPARE(store.values()["display.fontWeight"].toInt(),600);
            QCOMPARE(store.values()["ocr.fontWeight"].toInt(),600);
            QVERIFY(store.values()["display.lookupUnderline"].toBool());
            store.submit({{"display.fontWeight",500},{"display.letterSpacing",1.5},
                          {"display.outlineWidth",2.0},{"display.shadow",false},
                          {"display.lookupUnderline",false},{"ocr.fontWeight",700},
                          {"ocr.letterSpacing",-0.5},{"ocr.outlineWidth",1.0},
                          {"ocr.shadow",false}},KeyEdit::Keep,{});
            QTRY_COMPARE(store.pending(),0);
            QCOMPARE(app.snapshot().display.fontWeight,500);
            QCOMPARE(app.snapshot().display.letterSpacing,1.5);
            QCOMPARE(app.snapshot().display.outlineWidth,2.0);
            QVERIFY(!app.snapshot().display.shadow);
            QVERIFY(!app.snapshot().display.lookupUnderline);
            QCOMPARE(store.values()["ocr.fontWeight"].toInt(),700);
            QCOMPARE(store.values()["ocr.letterSpacing"].toDouble(),-0.5);
        }
        AppComposition app;
        SettingsStore store(app,path);
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        QCOMPARE(store.values()["display.fontWeight"].toInt(),500);
        QCOMPARE(store.values()["display.letterSpacing"].toDouble(),1.5);
        QCOMPARE(store.values()["display.outlineWidth"].toDouble(),2.0);
        QCOMPARE(store.values()["display.shadow"].toBool(),false);
        QCOMPARE(store.values()["display.lookupUnderline"].toBool(),false);
        QCOMPARE(store.values()["ocr.fontWeight"].toInt(),700);
        QCOMPARE(store.values()["ocr.letterSpacing"].toDouble(),-0.5);
        QCOMPARE(store.values()["ocr.outlineWidth"].toDouble(),1.0);
        QCOMPARE(store.values()["ocr.shadow"].toBool(),false);
        const auto font=store.previewFont(QStringList{"Meiryo"},18,500,1.5);
        QCOMPARE(font.weight(),QFont::Medium);
        QCOMPARE(font.letterSpacingType(),QFont::AbsoluteSpacing);
        QCOMPARE(font.letterSpacing(),1.5);
        for(const auto& language:QStringList{"ja","zh","en"}) {
            const auto fonts=store.availableFonts(language);
            QVERIFY(!fonts.isEmpty());
            for(const auto& family:fonts) {
                QVERIFY(QFontDatabase::isSmoothlyScalable(family));
                QVERIFY(!family.startsWith('@'));
                QVERIFY(!family.trimmed().isEmpty());
            }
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
        const QSize expectedInitial(std::min(1000, std::max(1, available.width() * 9 / 10)),
                                    std::min(700, std::max(1, available.height() * 9 / 10)));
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
        auto displayTab=root->findChild<QQuickItem*>("livePage");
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
        auto* historyTab = root->findChild<QQuickItem*>("historyPage");
        QVERIFY(historyTab && QMetaObject::invokeMethod(historyTab, "click"));
        QVERIFY(QMetaObject::invokeMethod(root,"edit",Q_ARG(QVariant,"display.historyLimit"),Q_ARG(QVariant,20)));
        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "ocr.fontSizePt"), Q_ARG(QVariant, 73)));
        QVERIFY(root->setProperty("keyIntent", QStringLiteral("clear")));
        auto save=root->findChild<QQuickItem*>("saveSettings");
        QVERIFY(save && save->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(save,"click"));
        QTRY_COMPARE(store.pending(), 0);
        QVERIFY(!store.problem().isEmpty());
        QCOMPARE(app.snapshot().revision, 0ULL);
        QVERIFY(root->property("hasChanges").toBool());
        QCOMPARE(root->property("keyIntent").toString(), QStringLiteral("clear"));
        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "ocr.fontSizePt"), Q_ARG(QVariant, 24)));
        QVERIFY(QMetaObject::invokeMethod(save, "click"));
        QTRY_COMPARE(app.snapshot().revision,1ULL);
        QCOMPARE(app.snapshot().display.historyLimit,20u);
        QTRY_COMPARE(store.pending(),0);
        QVERIFY(file.open(QIODevice::ReadOnly));
        auto json=QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(json["display"].toObject()["historyLimit"].toInt(),20);
        QCOMPARE(json["extra"].toInt(),4);
        QCOMPARE(json["recognition"].toObject()["future"].toInt(),5);
        QCOMPARE(json["ocr"].toObject()["fontSizePt"].toInt(), 24);
        QVERIFY(json["cloud"].toObject()["apiKey"].toString().isEmpty());
        QCOMPARE(root->property("keyIntent").toString(), QStringLiteral("keep"));
    }
    void workbenchStyleControls() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        app.ocr().restore(false);
        QTest::failOnWarning(QRegularExpression(".*"));
        QVERIFY(store.installForm(nullptr, &app.ocr()));
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        app.desktop().command(DesktopViewModel::Settings);
        QQuickView* form = nullptr;
        for (auto* window : QGuiApplication::topLevelWindows()) {
            auto* view = qobject_cast<QQuickView*>(window);
            if (view && view->rootObject() && view->rootObject()->objectName() == "workbench")
                form = view;
        }
        QVERIFY(form);
        QTRY_VERIFY(form->isExposed());
        auto* root = form->rootObject();
        const auto item = [root](const char* name) { return root->findChild<QQuickItem*>(name); };
        const auto click = [&](const char* name) {
            auto* button = item(name);
            return button && button->isVisible() && button->isEnabled() && QMetaObject::invokeMethod(button, "click");
        };
        const auto output = qEnvironmentVariable("MYASR_UI_SCREENSHOTS");
        if (!output.isEmpty()) {
            QVERIFY(QDir().mkpath(output));
            app.dispatch(Visibility{false});
            store.submit({{"display.theme", "light"}}, KeyEdit::Keep, {});
            QTRY_COMPARE(store.pending(), 0);
            QVERIFY(QMetaObject::invokeMethod(root, "reset"));
            for (const auto& tab : QStringList{"livePage", "ocrPage", "dictionaryPage"}) {
                form->resize(976, tab == "livePage" ? 674 : 550);
                QVERIFY(click(qPrintable(tab)));
                QTest::qWait(500);
                QVERIFY(form->grabWindow().save(QDir(output).filePath(tab + ".png")));
            }
            QVERIFY(click("livePage"));
            QVERIFY(QMetaObject::invokeMethod(root, "reset"));
        }
        auto* font = item("fontFamily");
        QVERIFY(font && font->property("count").toInt() > 0);
        QVERIFY(!item("saveSettings")->isVisible());
        QVERIFY(click("ocrPage"));
        QVERIFY(!app.ocr().ocrMode());
        QVERIFY(!item("opacitySlider")->isVisible());
        auto* gap = item("ocr.letterSpacing");
        QVERIFY(gap && gap->isVisible());
        gap->forceActiveFocus();
        QTest::keyClick(form, Qt::Key_Up);
        QTRY_COMPARE(root->property("edits").toMap().value("ocr.letterSpacing").toDouble(), 0.5);
        QVERIFY(click("shadow"));
        QVERIFY(click("dictionaryPage"));
        QVERIFY(item("saveSettings")->isVisible());
        QVERIFY(click("lookupUnderline"));
        QVERIFY(click("historyPage"));
        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "display.historyLimit"), Q_ARG(QVariant, 19)));
        QVERIFY(click("livePage"));
        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "display.fontSizePt"), Q_ARG(QVariant, 27)));
        QSignalSpy saved(&store, &SettingsStore::saved);
        QVERIFY(click("saveSettings"));
        QTRY_COMPARE(store.pending(), 0);
        QCOMPARE(saved.size(), 1);
        QCOMPARE(store.values()["display.historyLimit"].toInt(), 19);
        QCOMPARE(store.values()["display.fontSizePt"].toInt(), 27);
        QVERIFY(!store.values()["display.lookupUnderline"].toBool());
        QVERIFY(click("ocrPage"));
        QVERIFY(!item("shadow")->property("checked").toBool());
        QVERIFY(!item("saveSettings")->isVisible());
        QCOMPARE(store.values()["ocr.letterSpacing"].toDouble(), 0.5);
        QVERIFY(!store.values()["ocr.shadow"].toBool());
        QVERIFY(click("shadow"));
        QVERIFY(click("dictionaryPage"));
        QVERIFY(click("lookupUnderline"));
        QVERIFY(click("historyPage"));
        QVERIFY(click("discardSettings"));
        QVERIFY(!root->property("hasChanges").toBool());
        QVERIFY(!item("lookupUnderline")->property("checked").toBool());
        QVERIFY(click("ocrPage"));
        QVERIFY(!item("shadow")->property("checked").toBool());
        QVERIFY(click("livePage"));
        QVERIFY(item("shadow")->property("checked").toBool());
        QCOMPARE(item("display.letterSpacing")->property("value").toInt(), 0);
        QVERIFY(!app.ocr().ocrMode());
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
        const QStringList tabs{"livePage", "historyPage", "ocrPage", "dictionaryPage"};
        const QStringList names{"live", "history", "ocr", "dict"};
        const QList<int> pages{0, 1, 5, 4};
        for (const QString theme : {QStringLiteral("light"), QStringLiteral("dark")}) {
            store.submit({{"display.theme", theme}}, KeyEdit::Keep, {});
            QTRY_COMPARE(store.pending(), 0);
            QTRY_COMPARE(root->property("dark").toBool(), theme == "dark");
            form->resize(980, 680);
            QTRY_COMPARE(root->size(), QSizeF(980, 680));
            auto* save = root->findChild<QQuickItem*>("saveSettings");
            QVERIFY(save && !save->isEnabled());
            auto* route = root->findChild<QQuickItem*>("recognitionRoute");
            QVERIFY(route);
            route->forceActiveFocus();
            QTest::keyClick(form, Qt::Key_Space);
            auto* popup = route->property("popup").value<QObject*>();
            QVERIFY(popup);
            QTRY_VERIFY(popup->property("visible").toBool());
            QTest::keyClick(form, Qt::Key_Down);
            auto* list = popup->property("contentItem").value<QQuickItem*>();
            QVERIFY(list);
            QTRY_COMPARE(list->property("currentIndex").toInt(), 1);
            auto* option = list->property("currentItem").value<QQuickItem*>();
            QVERIFY(option);
            auto* label = option->property("contentItem").value<QQuickItem*>();
            auto* background = option->property("background").value<QQuickItem*>();
            QVERIFY(label && background);
            QCOMPARE(label->property("text").toString(), QStringLiteral("云端分段"));
            QCOMPARE(background->property("color").value<QColor>(), root->property("accent").value<QColor>());
            QCOMPARE(label->property("color").value<QColor>(), theme == "dark" ? QColor("#0a3729") : QColor("#ffffff"));
            capture(*form, "dropdown-" + theme);
            QTest::keyClick(form, Qt::Key_Escape);
            QTRY_VERIFY(!popup->property("visible").toBool());
            QCOMPARE(route->property("currentIndex").toInt(), 0);
            auto* themeChoice = root->findChild<QQuickItem*>("themeChoice");
            QVERIFY(themeChoice && QMetaObject::invokeMethod(themeChoice, "click"));
            capture(*form, "theme-" + theme);
            QTest::keyClick(form, Qt::Key_Escape);
            for (int i = 0; i < tabs.size(); ++i) {
                auto* tab = root->findChild<QQuickItem*>(tabs[i]);
                QVERIFY(tab && QMetaObject::invokeMethod(tab, "click"));
                QCOMPARE(root->property("page").toInt(), pages[i]);
                QCOMPARE(root->findChild<QQuickItem*>("lookupUnderline")->isVisible(), pages[i] == 4);
                QCOMPARE(root->findChild<QQuickItem*>("fontFamily")->isVisible(), pages[i] == 0 || pages[i] == 5);
                QVERIFY(!app.ocr().ocrMode());
                if (tabs[i] == "dictionaryPage") {
                    auto* reading = root->findChild<QQuickItem*>("sampleReadingAndPos");
                    auto* badge = root->findChild<QQuickItem*>("sampleLevelBadge");
                    QVERIFY(reading && badge);
                    QTRY_COMPARE(reading->property("text").toString(), QStringLiteral("ゆうやけ  ·  名詞"));
                    QVERIFY(reading->isVisible());
                    QVERIFY(!badge->isVisible());
                }
                capture(*form, names[i] + "-" + theme);
                if (i == 0 && !screenshots.isEmpty()) {
                    auto* expand = root->findChild<QQuickItem*>("recognitionPage");
                    QVERIFY(expand && QMetaObject::invokeMethod(expand, "click"));
                    capture(*form, "recognition-" + theme);
                    for (const QString route : {QStringLiteral("cloudFile"), QStringLiteral("cloudRealtime")}) {
                        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "recognition.route"), Q_ARG(QVariant, route)));
                        capture(*form, route + "-" + theme);
                    }
                    QVERIFY(QMetaObject::invokeMethod(root, "reset"));
                    QVERIFY(QMetaObject::invokeMethod(expand, "click"));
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
        auto* mainText = preview->findChild<QQuickItem*>("mainText");
        QVERIFY(mainText);
        const auto textImage = [&]() {
            const auto image = form->grabWindow();
            const auto factor = image.devicePixelRatio();
            const auto box = mainText->mapRectToScene(mainText->boundingRect());
            return image.copy(QRectF(box.topLeft() * factor, box.size() * factor).toAlignedRect());
        };
        QTest::mouseMove(form, QPoint(5, 5));
        QTest::qWait(150);
        const auto plain = textImage();
        QVERIFY(!plain.isNull());
        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "display.outlineWidth"), Q_ARG(QVariant, 2)));
        QTest::qWait(150);
        const auto outlined = textImage();
        capture(*form, "voice-outline");
        QCOMPARE(plain.size(), outlined.size());
        QVERIFY2(plain != outlined, "Changing the outline must repaint the caption");
        QVERIFY(QMetaObject::invokeMethod(root, "reset"));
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
        QVERIFY(QMetaObject::invokeMethod(live, "click"));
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
        auto* history = root->findChild<QQuickItem*>("historyPage");
        QVERIFY(history && QMetaObject::invokeMethod(history,"click"));
        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "display.historyLimit"), Q_ARG(QVariant, 17)));
        QVERIFY(save->isEnabled() && QMetaObject::invokeMethod(save, "click"));
        QTRY_COMPARE(app.snapshot().display.historyLimit, 17u);
        QVERIFY(QMetaObject::invokeMethod(live,"click"));
        QTRY_VERIFY(!save->isEnabled() && retry->isEnabled());
        QCOMPARE(app.snapshot().wait, WaitReason::CloudRetryExhausted);

        const auto savedRevision = app.snapshot().revision;
        QVERIFY(QMetaObject::invokeMethod(root, "edit", Q_ARG(QVariant, "display.fontSizePt"), Q_ARG(QVariant, 23)));
        QVERIFY(QMetaObject::invokeMethod(retry, "click"));
        QTRY_COMPARE(app.snapshot().phase, Phase::Running);
        QVERIFY(!retry->isVisible());
        QCOMPARE(app.snapshot().revision, savedRevision);
        QCOMPARE(app.snapshot().display.historyLimit, 17u);
        QVERIFY(root->property("hasChanges").toBool());
        QVERIFY(QMetaObject::invokeMethod(live,"click"));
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
    void colorPickerTransactions() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        app.ocr().restore(false);
        QVERIFY(store.installForm(nullptr, &app.ocr()));
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        app.desktop().command(DesktopViewModel::Settings);
        QQuickView* form = nullptr;
        for (auto* window : QGuiApplication::topLevelWindows()) {
            auto* view = qobject_cast<QQuickView*>(window);
            if (view && view->rootObject() && view->rootObject()->objectName() == "workbench")
                form = view;
        }
        QVERIFY(form);
        QTRY_VERIFY(form->isExposed());
        auto* root = form->rootObject();
        auto* button = root->findChild<QQuickItem*>("display.foreground");
        auto* dialog = root->findChild<QObject*>("display.foregroundDialog");
        auto* cancel = dialog ? dialog->findChild<QObject*>("display.foregroundCancel") : nullptr;
        auto* accept = dialog ? dialog->findChild<QObject*>("display.foregroundAccept") : nullptr;
        QVERIFY(button && dialog && cancel && accept);
        const auto original = store.values()["display.foreground"].toString();

        QVERIFY(QMetaObject::invokeMethod(button, "click"));
        QTRY_VERIFY(dialog->property("visible").toBool());
        QCOMPARE(dialog->property("selectedColor").value<QColor>(), QColor(original));
        QVERIFY(dialog->setProperty("selectedColor", QColor("#123456")));
        QTRY_COMPARE(root->property("edits").toMap().value("display.foreground").toString(), QString("#123456"));
        QVERIFY(QMetaObject::invokeMethod(cancel, "click"));
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY(!root->property("edits").toMap().contains("display.foreground"));

        QVERIFY(QMetaObject::invokeMethod(button, "click"));
        QTRY_VERIFY(dialog->property("visible").toBool());
        QCOMPARE(dialog->property("selectedColor").value<QColor>(), QColor(original));
        QQuickItem* hexInput = nullptr;
        QQuickItem* colorPicker = nullptr;
        QQuickItem* screenPicker = nullptr;
        QQuickWindow* popup = nullptr;
        for (auto* window : QGuiApplication::topLevelWindows()) {
            auto* quick = qobject_cast<QQuickWindow*>(window);
            if (!quick || !quick->isVisible()) continue;
            QList<QQuickItem*> pending{quick->contentItem()};
            while (!pending.isEmpty()) {
                auto* item = pending.takeLast();
                if (item->objectName() == "display.foregroundHexInput") { hexInput = item; popup = quick; }
                if (item->objectName() == "display.foregroundColorField") colorPicker = item;
                if (item->objectName() == "display.foregroundScreenPicker") screenPicker = item;
                pending.append(item->childItems());
            }
            if (hexInput) break;
        }
        QVERIFY(hexInput && colorPicker && screenPicker);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTRY_VERIFY(screenPicker->width() > 0 && screenPicker->height() > 0);
        // Popup.opened can precede the layout pass that centers the dialog.
        QSignalSpy frames(popup, &QQuickWindow::frameSwapped);
        popup->update();
        QTRY_VERIFY(frames.size() > 0);
        const auto screenshots = qEnvironmentVariable("MYASR_UI_SCREENSHOTS");
        if (!screenshots.isEmpty()) {
            QVERIFY(QDir().mkpath(screenshots));
            QVERIFY(popup->grabWindow().save(QDir(screenshots).filePath("color-picker.png")));
        }
        const auto screenPickerPos = screenPicker->mapToScene(QPointF(screenPicker->width() / 2, screenPicker->height() / 2)).toPoint();
        if (qEnvironmentVariableIsSet("MYASR_NATIVE_PICKER_TEST")) {
            const auto cursor = QCursor::pos();
            const auto restoreCursor = qScopeGuard([&] { QCursor::setPos(cursor); });
            int index = 0;
            for (auto* screen : QGuiApplication::screens()) {
                QQuickWindow target;
                target.setFlags(Qt::Tool | Qt::WindowDoesNotAcceptFocus | Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint);
                target.setScreen(screen);
                target.setGeometry(QRect(screen->availableGeometry().topLeft() + QPoint(15, 15), QSize(80, 80)));
                const QColor expected(32, 103, 128 + index++);
                target.setColor(expected);
                target.show();
                QTRY_VERIFY(target.isExposed());
                const auto center = screenPicker->mapToScene(screenPicker->boundingRect().center()).toPoint();
                QCursor::setPos(popup->mapToGlobal(center));
                POINT point{};
                QVERIFY(GetCursorPos(&point));
                QVERIFY(WindowFromPoint(point) == reinterpret_cast<HWND>(popup->winId()));
                INPUT mouse{};
                mouse.type = INPUT_MOUSE;
                mouse.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
                QVERIFY(SendInput(1, &mouse, sizeof(INPUT)) == 1);
                mouse.mi.dwFlags = MOUSEEVENTF_LEFTUP;
                auto release = qScopeGuard([&] { SendInput(1, &mouse, sizeof(INPUT)); });
                QTRY_VERIFY(screenPicker->property("selecting").toBool());
                QCursor::setPos(target.geometry().center());
                QTRY_VERIFY(screenPicker->property("moved").toBool());
                QTRY_COMPARE(dialog->property("selectedColor").value<QColor>(), expected);
                QVERIFY(SendInput(1, &mouse, sizeof(INPUT)) == 1);
                release.dismiss();
                QTRY_VERIFY(!screenPicker->property("selecting").toBool());
                QCOMPARE(hexInput->property("text").toString(), expected.name().toUpper());
                QCOMPARE(root->property("edits").toMap().value("display.foreground").toString(), expected.name().toUpper());
                QCOMPARE(store.values()["display.foreground"].toString(), original);
                qInfo() << "Screen picker passed on display" << index << "at scale" << target.devicePixelRatio();
            }
            QVERIFY(QMetaObject::invokeMethod(cancel, "click"));
            QTRY_VERIFY(!dialog->property("visible").toBool());
            QVERIFY(QMetaObject::invokeMethod(button, "click"));
            QTRY_VERIFY(dialog->property("visible").toBool());
        }
        QTest::mousePress(popup, Qt::LeftButton, Qt::NoModifier, screenPickerPos);
        QVERIFY(screenPicker->property("selecting").toBool());
        QTest::mouseMove(popup, screenPickerPos + QPoint(10, 0));
        QTRY_VERIFY(screenPicker->property("moved").toBool());
        QVERIFY(dialog->setProperty("selectedColor", QColor("#123456")));
        QTest::keyClick(popup, Qt::Key_Escape);
        QVERIFY(!screenPicker->property("selecting").toBool());
        QCOMPARE(dialog->property("selectedColor").value<QColor>(), QColor(original));
        QVERIFY(dialog->property("visible").toBool());
        QTest::mouseRelease(popup, Qt::LeftButton, Qt::NoModifier, screenPickerPos + QPoint(10, 0));
        QTest::keyClick(popup, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY(!root->property("edits").toMap().contains("display.foreground"));
        QVERIFY(QMetaObject::invokeMethod(button, "click"));
        QTRY_VERIFY(dialog->property("visible").toBool());
        QTest::mouseClick(popup, Qt::LeftButton, Qt::NoModifier,
                          colorPicker->mapToScene(QPointF(colorPicker->width() * .3, colorPicker->height() * .3)).toPoint());
        QTRY_VERIFY(dialog->property("selectedColor").value<QColor>() != QColor(original));
        auto* hue = dialog->findChild<QQuickItem*>("display.foregroundHue");
        QVERIFY(hue);
        const auto beforeHue = dialog->property("selectedColor").value<QColor>();
        QTest::mouseClick(popup, Qt::LeftButton, Qt::NoModifier,
                          hue->mapToScene(QPointF(hue->width() * .75, hue->height() / 2)).toPoint());
        QTRY_VERIFY(dialog->property("selectedColor").value<QColor>() != beforeHue);
        QVERIFY(hexInput->property("text").isValid());
        hexInput->forceActiveFocus();
        QVERIFY(QMetaObject::invokeMethod(hexInput, "selectAll"));
        QInputMethodEvent input;
        input.setCommitString(QStringLiteral("#2468AC"));
        QVERIFY(QCoreApplication::sendEvent(hexInput, &input));
        QTRY_COMPARE(dialog->property("selectedColor").value<QColor>(), QColor("#2468AC"));
        QVERIFY(QMetaObject::invokeMethod(accept, "click"));
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(root->property("edits").toMap().value("display.foreground").toString(), QString("#2468AC"));
        QVERIFY(QMetaObject::invokeMethod(button, "click"));
        QTRY_VERIFY(dialog->property("visible").toBool());
        QCOMPARE(dialog->property("selectedColor").value<QColor>(), QColor("#2468AC"));
        QVERIFY(dialog->setProperty("selectedColor", QColor("#CC5533")));
        QTest::keyClick(popup, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(root->property("edits").toMap().value("display.foreground").toString(), QString("#2468AC"));
        QTRY_VERIFY(!dialog->property("visible").toBool());
        form->close();
        QTest::qWait(200);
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
