#include "resources/SettingsStore.h"
#include "resources/SettingsCodec.h"
#include "resources/ModelStore.h"
#include "ModelStream.h"
#include "desktop/DesktopViewModel.h"
#include "desktop/OcrController.h"
#include "desktop/WorkbenchViewModel.h"
#include "desktop/WorkbenchWindow.h"
#include "lexicon/VocabularyIndex.h"
#include <QFile>
#include <QFontDatabase>
#include <QDir>
#include <QQuickItem>
#include <QScopeGuard>
#include <QQmlContext>
#include <QQmlExpression>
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

namespace {
QQuickView* openWorkbench(AppComposition& app) {
    app.desktop().command(DesktopViewModel::Settings);
    for (auto* window : QGuiApplication::topLevelWindows()) {
        auto* view = qobject_cast<QQuickView*>(window);
        if (view && view->rootObject() && view->rootObject()->objectName() == "workbench")
            return view;
    }
    return nullptr;
}

QQuickItem* pageItem(QQuickItem* root, const QString& name) {
    // A Loader can defer deletion of its old page until the next event turn.
    auto* loader = root->findChild<QQuickItem*>("pageLoader");
    auto* page = loader ? loader->property("item").value<QQuickItem*>() : nullptr;
    return page ? page->findChild<QQuickItem*>(name) : nullptr;
}

bool clickItem(QQuickItem* root, const QString& name) {
    for (auto* button : root->findChildren<QQuickItem*>(name)) {
        if (button->isVisible() && button->isEnabled())
            return QMetaObject::invokeMethod(button, "click");
    }
    return false;
}

void capture(QQuickView& window, const QString& name) {
    const auto directory = qEnvironmentVariable("MYASR_UI_SCREENSHOTS");
    if (directory.isEmpty()) return;
    QVERIFY(QDir().mkpath(directory));
    QTest::qWait(120);
    QVERIFY(window.grabWindow().save(QDir(directory).filePath(name + ".png")));
}
}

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
        installWorkbench(app, store, nullptr, &controller);
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        QCOMPARE(store.values()["display.mode"].toString(),QStringLiteral("voice"));
        QCOMPARE(store.values()["ocr.fontFamilies"].toStringList(),QStringList{"Meiryo"});
        QCOMPARE(store.values()["ocr.fontSizePt"].toDouble(),23.);
        QCOMPARE(store.values()["ocr.foreground"].toString(),QStringLiteral("#AABBCC"));
        for (const auto* field : {"display.outlineColor", "ocr.outlineColor"}) {
            QVERIFY(store.values().contains(field));
            QVERIFY(store.values()[field].toString().isEmpty());
        }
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
        auto* form = openWorkbench(app);
        QVERIFY(form);
        QTRY_VERIFY(form->isExposed());
        auto* vm = form->rootObject()->property("vm").value<WorkbenchViewModel*>();
        QVERIFY(vm);
        vm->setRoute("cloudFile");
        controller.setOcrMode(true);
        QTRY_COMPARE(vm->page(), WorkbenchViewModel::Ocr);
        vm->setForeground("#112233");
        vm->saveAll();
        QTRY_COMPARE(store.pending(),0);
        QCOMPARE(store.values()["ocr.foreground"].toString(),QStringLiteral("#112233"));
        QCOMPARE(app.snapshot().route,Route::CloudFile);
        QCOMPARE(saved.count(),2);
        QVERIFY(!vm->hasChanges());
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
    void independentSaveErrors() {
        QTemporaryDir dir;
        const auto path = dir.filePath("settings.json");
        AppComposition app;
        SettingsStore store(app, path);
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        QVERIFY(QDir().mkdir(path));
        store.saveMode("ocr");
        store.saveGeometry({"screen", 3, 4, 500});
        QTRY_COMPARE(store.pending(), 0);
        QVERIFY(store.problem().contains("模式"));
        QVERIFY(store.problem().contains("浮窗位置"));

        QVERIFY(QDir().rmdir(path));
        store.saveGeometry({"screen", 3, 4, 500});
        QTRY_COMPARE(store.pending(), 0);
        QVERIFY(!store.problem().contains("浮窗位置"));
        QVERIFY(store.problem().contains("模式"));

        store.submit({}, KeyEdit::Set, "invalid key");
        store.saveMode("ocr");
        store.saveTheme("dark");
        QTRY_COMPARE(store.pending(), 0);
        QVERIFY(!store.problem().contains("模式"));
        QVERIFY(store.problem().contains("ASCII"));
        QVERIFY(!store.hasKey());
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
            QVERIFY(codec::valid(prefix+"outlineColor",""));
            QVERIFY(codec::valid(prefix+"outlineColor","#12aBcD"));
            QVERIFY(!codec::valid(prefix+"outlineColor","#8012ABCD"));
            QVERIFY(!codec::valid(prefix+"outlineColor","red"));
            QVERIFY(!codec::valid(prefix+"outlineColor",0));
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
                          {"display.outlineWidth",2.0},{"display.outlineColor","#224488"},{"display.shadow",false},
                          {"display.lookupUnderline",false},{"ocr.fontWeight",700},
                          {"ocr.letterSpacing",-0.5},{"ocr.outlineWidth",1.0},
                          {"ocr.outlineColor","#8A2134"},{"ocr.shadow",false}},KeyEdit::Keep,{});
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
        QCOMPARE(app.desktop().view().value("outlineColor").toString(), QStringLiteral("#224488"));
        QCOMPARE(store.values()["display.shadow"].toBool(),false);
        QCOMPARE(store.values()["display.lookupUnderline"].toBool(),false);
        QCOMPARE(store.values()["ocr.fontWeight"].toInt(),700);
        QCOMPARE(store.values()["ocr.letterSpacing"].toDouble(),-0.5);
        QCOMPARE(store.values()["ocr.outlineWidth"].toDouble(),1.0);
        QCOMPARE(store.values()["ocr.outlineColor"].toString(), QStringLiteral("#8A2134"));
        QCOMPARE(store.values()["ocr.shadow"].toBool(),false);
        const auto font = app.desktop().view().value("font").value<QFont>();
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
        store.saveTheme("dark");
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
        installWorkbench(app, store, nullptr, &app.ocr());
        store.load();
        QTRY_VERIFY(store.ready());
        QVERIFY(!store.needsRepair());
        QCOMPARE(app.snapshot().display.backgroundOpacity, 0.92);
        QCOMPARE(app.snapshot().display.historyLimit, 14u);
        QVERIFY(store.hasKey());
        QVERIFY(!QJsonDocument::fromVariant(store.values()).toJson().contains("fixture"));
        auto* form = openWorkbench(app);
        QVERIFY(form);
        QTRY_VERIFY(form->isExposed());
        auto* root = form->rootObject();
        auto* vm = root->property("vm").value<WorkbenchViewModel*>();
        QVERIFY(vm);
        const auto available = form->screen()->availableGeometry().size();
        const QSize expectedInitial(std::min(1000, std::max(1, available.width() * 9 / 10)),
                                    std::min(700, std::max(1, available.height() * 9 / 10)));
        QTRY_COMPARE(form->size(), expectedInitial);
        capture(*form, "workbench-initial");
        const QSize manualSize = form->minimumSize();
        form->resize(manualSize);
        QTRY_COMPARE(form->size(), manualSize);
        capture(*form, "workbench-minimum");
        form->close();
        QTRY_VERIFY(!form->isVisible());
        QCOMPARE(openWorkbench(app), form);
        QTRY_VERIFY(form->isExposed());
        QCOMPARE(form->size(), manualSize);
        form->resize(expectedInitial);
        vm->setRoute("cloudRealtime");
        vm->setFontSizePt(28);
        vm->setSecondaryFontSizePt(18);
        vm->setLookupFontSizePt(16);
        QVERIFY(clickItem(root, "typeSection"));
        const auto item = [root](const char* name) { return pageItem(root, name); };
        QTRY_VERIFY(item("display.fontSizePt") && item("display.secondaryFontSizePt"));
        QCOMPARE(item("display.fontSizePt")->property("value").toInt(), 28);
        QCOMPARE(item("display.secondaryFontSizePt")->property("value").toInt(), 18);
        QVERIFY(clickItem(root, "dictionaryPage"));
        QTRY_VERIFY(item("display.lookupFontSizePt"));
        QCOMPARE(item("display.lookupFontSizePt")->property("value").toInt(), 16);
        QVERIFY(clickItem(root, "livePage"));
        QCOMPARE(vm->fontSizePt(), 28.);
        QVERIFY(clickItem(root, "colorSection"));
        vm->setBackgroundOpacity(0.1);
        QTRY_VERIFY(item("contrastWarning") && item("contrastWarning")->isVisible());
        QVERIFY(clickItem(root, "restoreContrast"));
        QTRY_VERIFY(!item("contrastWarning") || !item("contrastWarning")->isVisible());
        auto* keyField = item("cloudKey");
        QVERIFY(keyField && !keyField->isVisible());
        QVERIFY(clickItem(root, "editCloudKey"));
        QVERIFY(keyField->isVisible());
        QVERIFY(keyField->property("text").toString().isEmpty());
        QVERIFY(clickItem(root, "clearCloudKey"));
        QCOMPARE(vm->keyIntent(), QStringLiteral("clear"));
        QVERIFY(clickItem(root, "editCloudKey"));
        QCOMPARE(vm->keyIntent(), QStringLiteral("keep"));
        for (const QString theme : {QStringLiteral("light"), QStringLiteral("dark")}) {
            vm->setTheme(theme);
            const bool dark = theme == "dark";
            QTRY_COMPARE(QGuiApplication::styleHints()->colorScheme(), dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
            QTRY_COMPARE(keyField->property("placeholderTextColor").value<QColor>(), dark ? QColor("#c9b9bb") : QColor("#756267"));
        }
        bool warningVisible = false;
        for (auto* label : root->findChildren<QQuickItem*>()) {
            const auto text = label->property("text").toString();
            if (label->isVisible() && text.contains("OpenAI") && text.contains(QStringLiteral("静音帧"))
                && text.contains(QStringLiteral("可能产生费用"))) warningVisible = true;
        }
        QVERIFY(warningVisible);
        QTRY_COMPARE(store.pending(), 0);
        QCOMPARE(store.values().value("display.theme").toString(), QStringLiteral("dark"));
        const auto themeRevision = app.snapshot().revision;
        form->close();
        QTRY_VERIFY(!form->isVisible());
        QCOMPARE(app.snapshot().revision, themeRevision);
        QCOMPARE(openWorkbench(app), form);
        QTRY_VERIFY(form->isExposed());
        QCOMPARE(vm->fontSizePt(), 20.);
        QCOMPARE(vm->theme(), QStringLiteral("dark"));
        QVERIFY(!vm->hasChanges());
        vm->setHistoryLimit(20);
        QVERIFY(clickItem(root, "ocrPage"));
        vm->setFontSizePt(73);
        vm->clearKey();
        QVERIFY(clickItem(root, "saveSettings"));
        QTRY_COMPARE(store.pending(), 0);
        QVERIFY(!store.problem().isEmpty());
        QCOMPARE(app.snapshot().revision, themeRevision);
        QVERIFY(vm->hasChanges());
        QCOMPARE(vm->keyIntent(), QStringLiteral("clear"));
        vm->setFontSizePt(24);
        QVERIFY(clickItem(root, "saveSettings"));
        QTRY_COMPARE(app.snapshot().revision, themeRevision + 1);
        QCOMPARE(app.snapshot().display.historyLimit, 20u);
        QTRY_COMPARE(store.pending(), 0);
        QVERIFY(file.open(QIODevice::ReadOnly));
        auto json = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(json["display"].toObject()["historyLimit"].toInt(), 20);
        QCOMPARE(json["extra"].toInt(), 4);
        QCOMPARE(json["recognition"].toObject()["future"].toInt(), 5);
        QCOMPARE(json["ocr"].toObject()["fontSizePt"].toInt(), 24);
        QVERIFY(json["cloud"].toObject()["apiKey"].toString().isEmpty());
        QCOMPARE(vm->keyIntent(), QStringLiteral("keep"));
    }

    void workbenchStyleControls() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        app.ocr().restore(false);
        QTest::failOnWarning(QRegularExpression(".*"));
        installWorkbench(app, store, nullptr, &app.ocr());
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        auto* form = openWorkbench(app);
        QVERIFY(form);
        QTRY_VERIFY(form->isExposed());
        QCOMPARE(form->title(), QStringLiteral("FrameMate"));
        auto* root = form->rootObject();
        auto* vm = root->property("vm").value<WorkbenchViewModel*>();
        QVERIFY(vm);
        const auto item = [root](const char* name) { return pageItem(root, name); };
        const auto click = [root](const char* name) { return clickItem(root, name); };
        if (!qEnvironmentVariableIsEmpty("MYASR_UI_SCREENSHOTS")) {
            app.dispatch(Visibility{false});
            vm->setTheme("light");
            QTRY_COMPARE(store.pending(), 0);
            form->resize(1000, 700);
            for (const auto* tab : {"livePage", "ocrPage", "dictionaryPage"}) {
                QVERIFY(click(tab));
                capture(*form, tab);
            }
            QVERIFY(click("livePage"));
        }
        for (const auto name : {"historyPage", "desktopView", "recognitionPage", "previewMoveHandle",
                                "appearanceSample", "secondaryAppearanceSample", "lookupAppearanceSample",
                                "fontFamily", "opacitySlider", "shadow"}) {
            QVERIFY2(!root->findChild<QQuickItem*>(name), name);
        }
        auto* save = root->findChild<QQuickItem*>("saveSettings");
        QVERIFY(save && !save->isVisible());
        app.dispatch(Visibility{false});
        QTRY_VERIFY(item("voiceAction") && item("voiceAction")->property("text").toString() == QStringLiteral("开始"));
        const auto voiceActionSize = item("voiceAction")->size();
        QVERIFY(click("ocrPage"));
        QTRY_VERIFY(item("startOcr"));
        auto* ocrAction = item("startOcr");
        QCOMPARE(ocrAction->property("text").toString(), QStringLiteral("开始"));
        QTRY_COMPARE(ocrAction->size(), voiceActionSize);
        QVERIFY(click("livePage"));
        auto* limit = item("display.historyLimit");
        QVERIFY(limit && limit->isVisible());
        QCOMPARE(limit->property("from").toInt(), 1);
        QCOMPARE(limit->property("to").toInt(), 50);
        QCOMPARE(limit->property("value").toInt(), 10);
        limit->forceActiveFocus();
        QTest::keyClick(form, Qt::Key_Up);
        QTRY_COMPARE(vm->historyLimit(), 11);
        vm->setHistoryLimit(19);
        QCOMPARE(limit->property("value").toInt(), 19);
        QVERIFY(click("typeSection"));
        QTRY_VERIFY(item("fontFamily") && item("fontFamily")->property("count").toInt() > 0);
        vm->setFontSizePt(27);
        QVERIFY(click("ocrPage"));
        QVERIFY(!app.ocr().ocrMode());
        QTRY_VERIFY(!item("display.historyLimit"));
        QVERIFY(click("typeSection"));
        QTRY_VERIFY(item("ocr.letterSpacing"));
        auto* gap = item("ocr.letterSpacing");
        gap->forceActiveFocus();
        QTest::keyClick(form, Qt::Key_Up);
        QTRY_COMPARE(vm->letterSpacing(), 0.5);
        QVERIFY(click("effectsSection"));
        QVERIFY(click("ocr.outlineColor"));
        auto* outlineDialog = root->findChild<QObject*>("ocr.outlineColorDialog");
        QVERIFY(outlineDialog);
        QTRY_VERIFY(outlineDialog->property("opened").toBool());
        QVERIFY(vm->outlineColor().isEmpty());
        QCOMPARE(outlineDialog->property("selectedColor").value<QColor>(), QColor("#161226"));
        capture(*form, "ocr-outline-picker");
        QVERIFY(outlineDialog->setProperty("selectedColor", QColor("#125678")));
        QTRY_COMPARE(vm->outlineColor(), QStringLiteral("#125678"));
        QVERIFY(click("ocr.outlineColorCancel"));
        QTRY_VERIFY(!outlineDialog->property("visible").toBool());
        QVERIFY(vm->outlineColor().isEmpty());
        QVERIFY(click("ocr.outlineColor"));
        QTRY_VERIFY(outlineDialog->property("opened").toBool());
        QVERIFY(outlineDialog->setProperty("selectedColor", QColor("#125678")));
        QVERIFY(click("ocr.outlineColorAccept"));
        QTRY_VERIFY(!outlineDialog->property("visible").toBool());
        QVERIFY(click("shadow"));
        QVERIFY(click("dictionaryPage"));
        QVERIFY(!item("lookupAppearanceSample"));
        QVERIFY(save->isVisible());
        QVERIFY(click("lookupUnderline"));
        QSignalSpy saved(&store, &SettingsStore::saved);
        QVERIFY(click("saveSettings"));
        QTRY_COMPARE(store.pending(), 0);
        QCOMPARE(saved.size(), 1);
        QCOMPARE(store.values()["display.historyLimit"].toInt(), 19);
        QCOMPARE(store.values()["display.fontSizePt"].toInt(), 27);
        QVERIFY(!store.values()["display.lookupUnderline"].toBool());
        QCOMPARE(store.values()["ocr.letterSpacing"].toDouble(), 0.5);
        QCOMPARE(store.values()["ocr.outlineColor"].toString(), QStringLiteral("#125678"));
        QVERIFY(store.values()["display.outlineColor"].toString().isEmpty());
        QVERIFY(!store.values()["ocr.shadow"].toBool());
        QVERIFY(click("ocrPage"));
        QVERIFY(click("effectsSection"));
        QVERIFY(item("shadow") && !item("shadow")->property("checked").toBool());
        QVERIFY(!save->isVisible());
        QVERIFY(click("ocr.outlineColor"));
        outlineDialog = root->findChild<QObject*>("ocr.outlineColorDialog");
        QVERIFY(outlineDialog);
        QTRY_VERIFY(outlineDialog->property("opened").toBool());
        QCOMPARE(outlineDialog->property("selectedColor").value<QColor>(), QColor("#125678"));
        QVERIFY(click("ocr.outlineColorAutomatic"));
        QTRY_VERIFY(!outlineDialog->property("visible").toBool());
        QVERIFY(vm->outlineColor().isEmpty());
        QVERIFY(click("shadow"));
        QVERIFY(click("dictionaryPage"));
        QVERIFY(click("lookupUnderline"));
        QVERIFY(click("discardSettings"));
        QVERIFY(!vm->hasChanges());
        QVERIFY(item("lookupUnderline") && !item("lookupUnderline")->property("checked").toBool());
        QVERIFY(click("ocrPage"));
        QVERIFY(!vm->shadow());
        QCOMPARE(vm->outlineColor(), QStringLiteral("#125678"));
        vm->restoreStyle();
        QVERIFY(vm->outlineColor().isEmpty());
        QVERIFY(click("livePage"));
        QVERIFY(vm->shadow());
        QCOMPARE(vm->letterSpacing(), 0.);
        QVERIFY(!app.ocr().ocrMode());
    }
    void workbenchControlSizing() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        app.ocr().restore(false);
        app.dispatch(Visibility{false});
        QTest::failOnWarning(QRegularExpression(".*"));
        installWorkbench(app, store, nullptr, &app.ocr());
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        auto* form = openWorkbench(app);
        QVERIFY(form);
        QTRY_VERIFY(form->isExposed());
        auto* root = form->rootObject();
        auto* vm = root->property("vm").value<WorkbenchViewModel*>();
        QVERIFY(vm);
        const auto item = [root](const char* name) { return pageItem(root, name); };
        const auto click = [root](const char* name) { return clickItem(root, name); };
        const auto dropdownSize = QSizeF(176, 32);
        const auto initialSize = form->size();
        for (const auto& mode : {QStringLiteral("light"), QStringLiteral("dark")}) {
            const bool compact = mode == "dark";
            const auto size = compact ? form->minimumSize() : initialSize;
            form->resize(size);
            QTRY_COMPARE(root->size(), QSizeF(size));
            vm->setTheme(mode);
            QTRY_COMPARE(store.pending(), 0);
            QVERIFY(click("livePage"));
            const auto* themeButton = root->findChild<QQuickItem*>("themeChoice");
            const auto* voiceTab = root->findChild<QQuickItem*>("livePage");
            QVERIFY(themeButton && voiceTab);
            QTRY_COMPARE(themeButton->height(), voiceTab->height());
            // Retrying the selected theme must leave exactly that entry checked.
            auto* menu = root->findChild<QObject*>("themeMenu");
            QVERIFY(menu && click("themeChoice"));
            QTRY_VERIFY(menu->property("opened").toBool());
            const auto entries = menu->findChildren<QQuickItem*>();
            QQuickItem* selected = nullptr;
            for (auto* entry : entries)
                if (entry->property("mode").toString() == mode) selected = entry;
            QVERIFY(selected && selected->property("checked").toBool());
            QVERIFY(QMetaObject::invokeMethod(selected, "click"));
            QTRY_VERIFY(!menu->property("visible").toBool());
            QVERIFY(selected->property("checked").toBool());
            QCOMPARE(vm->theme(), mode);
            QVERIFY(!vm->hasChanges());
            QVERIFY(click("typeSection"));
            QVERIFY(click("colorSection"));
            for (const auto* name : {"recognitionRoute", "recognitionLanguage", "recognitionModel",
                                    "fontFamily", "fontWeight", "display.foreground"}) {
                QTRY_VERIFY(item(name));
                QTRY_COMPARE(item(name)->size(), dropdownSize);
            }
            QTRY_VERIFY(item("display.historyLimit") && item("opacitySlider") && item("resetStyle"));
            QCOMPARE(item("display.historyLimit")->size(), QSizeF(92, 32));
            QCOMPARE(item("opacitySlider")->height(), 32.);
            QCOMPARE(item("resetStyle")->height(), 32.);
            capture(*form, "controls-" + mode);

            const QString longFont = QStringLiteral("Example font family with a long descriptive name ").repeated(5).trimmed();
            vm->setFontFamily(longFont);
            auto* font = item("fontFamily");
            auto* fontLabel = font->property("contentItem").value<QQuickItem*>();
            QVERIFY(fontLabel);
            QTRY_VERIFY(fontLabel->property("truncated").toBool());
            QCOMPARE(fontLabel->property("text").toString(), longFont);
            font->forceActiveFocus();
            QTest::keyClick(form, Qt::Key_Space);
            auto* popup = font->property("popup").value<QObject*>();
            QVERIFY(popup);
            QTRY_VERIFY(popup->property("opened").toBool());
            QCOMPARE(popup->property("width").toDouble(), 320.);
            auto* list = popup->property("contentItem").value<QQuickItem*>();
            QVERIFY(list);
            QTest::keyClick(form, Qt::Key_Down);
            QTRY_COMPARE(list->property("currentIndex").toInt(), 1);
            QTest::keyClick(form, Qt::Key_Up);
            QTRY_COMPARE(list->property("currentIndex").toInt(), 0);
            auto* option = list->property("currentItem").value<QQuickItem*>();
            QVERIFY(option);
            auto* label = option->property("contentItem").value<QQuickItem*>();
            QVERIFY(label && label->property("truncated").toBool());
            QQmlExpression tip(qmlContext(label), label, "ToolTip.visible ? ToolTip.text : ''");
            QTRY_COMPARE(tip.evaluate().toString(), longFont);
            QTest::keyClick(form, Qt::Key_Escape);
            QTRY_VERIFY(!popup->property("visible").toBool());

            vm->setRoute("cloudRealtime");
            QVERIFY(click("editCloudKey"));
            QTRY_VERIFY(item("cloudKey") && item("cloudKey")->isVisible());
            QCOMPARE(item("cloudKey")->height(), 32.);
            const auto* save = root->findChild<QQuickItem*>("saveSettings");
            const auto* discard = root->findChild<QQuickItem*>("discardSettings");
            QVERIFY(save && discard);
            QTRY_COMPARE(save->size(), discard->size());

            QVERIFY(click("dictionaryPage"));
            const auto longPath = dir.filePath(QStringLiteral("long-dictionary-directory/").repeated(12) + "vocabulary.csv");
            vm->setCsvPath(longPath);
            QTRY_VERIFY(item("lookupUnderline"));
            QCOMPARE(item("lookupUnderline")->height(), 32.);
            const auto pathLabel = [&]() -> QQuickItem* {
                for (auto* label : root->findChildren<QQuickItem*>()) {
                    if (label->isVisible() && label->property("text").toString() == longPath)
                        return label;
                }
                return nullptr;
            };
            QTRY_VERIFY(pathLabel() && pathLabel()->property("truncated").toBool());
            QCOMPARE(pathLabel()->property("elide").toInt(), int(Qt::ElideLeft));
            capture(*form, "dictionary-controls-" + mode);
            QVERIFY(click("discardSettings"));
        }
    }
    void workbenchAndDesktop() {
        QTemporaryDir dir;
        // The replay below simulates a running local recognizer. Give the
        // workbench a matching installed model without contacting the network.
        myasr::test::ModelStream transport;
        auto spec = modelCatalog().at(1);
        spec.bytes = transport.payload.size();
        spec.sha256 = QCryptographicHash::hash(transport.payload, QCryptographicHash::Sha256).toHex();
        ModelStore models(dir.path(), transport, {spec});
        QTRY_VERIFY(models.ready());
        models.install(spec.id);
        QTRY_VERIFY(models.installed(spec.id) && !models.pending());
        models.setActiveModel(spec.id);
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
        installWorkbench(app, store, &models, &app.ocr());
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
        QTRY_COMPARE(app.desktop().view().value("main").toString(), QStringLiteral("山の向こうに、朝の光が見える。"));
        QVERIFY(!app.desktop().view().contains("history"));
        auto* form = openWorkbench(app);
        QVERIFY(form);
        QTRY_VERIFY(form->isExposed());
        auto* root = form->rootObject();
        auto* vm = root->property("vm").value<WorkbenchViewModel*>();
        QVERIFY(vm);
        auto* save = root->findChild<QQuickItem*>("saveSettings");
        QVERIFY(save && !save->isEnabled());
        auto* scroll = root->findChild<QQuickItem*>("pageScroll");
        QVERIFY(scroll);
        auto* viewport = scroll->property("contentItem").value<QQuickItem*>();
        QVERIFY(viewport);
        const auto click = [root](const char* name) { return clickItem(root, name); };
        const auto screenshots = !qEnvironmentVariableIsEmpty("MYASR_UI_SCREENSHOTS");
        const QStringList tabs{"livePage", "ocrPage", "dictionaryPage"};
        const QStringList names{"live", "ocr", "dict"};
        for (const QString theme : {QStringLiteral("light"), QStringLiteral("dark")}) {
            vm->setTheme(theme);
            QTRY_COMPARE(store.pending(), 0);
            QTRY_COMPARE(QGuiApplication::styleHints()->colorScheme(),
                         theme == "dark" ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
            const auto* overlay = app.overlay().rootObject();
            const auto* menu = overlay->findChild<QObject*>("captionMenu");
            const auto* button = overlay->findChild<QQuickItem*>("captionMenuButton");
            QVERIFY(menu && button);
            const auto* menuFrame = menu->property("background").value<QQuickItem*>();
            const auto* buttonFrame = button->property("background").value<QQuickItem*>();
            QVERIFY(menuFrame && buttonFrame);
            const QColor surface(theme == "dark" ? "#2d282d" : "#fffefd");
            const QColor selected(theme == "dark" ? "#513338" : "#ffe3de");
            QCOMPARE(menuFrame->property("color").value<QColor>(), surface);
            const auto buttonColor = buttonFrame->property("color").value<QColor>();
            QVERIFY(buttonColor == surface || buttonColor == selected);
            form->resize(1000, 700);
            QTRY_COMPARE(root->size(), QSizeF(1000, 700));
            QVERIFY(!save->isEnabled());
            auto* route = pageItem(root, "recognitionRoute");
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
            QCOMPARE(background->property("color").value<QColor>(), theme == "dark" ? QColor("#ff979b") : QColor("#ff7f83"));
            QCOMPARE(label->property("color").value<QColor>(), QColor("#381e27"));
            capture(*form, "dropdown-" + theme);
            QTest::keyClick(form, Qt::Key_Escape);
            QTRY_VERIFY(!popup->property("visible").toBool());
            QCOMPARE(route->property("currentIndex").toInt(), 0);
            auto* themeMenu = root->findChild<QObject*>("themeMenu");
            QVERIFY(themeMenu && click("themeChoice"));
            QTRY_VERIFY(themeMenu->property("visible").toBool());
            capture(*form, "theme-" + theme);
            QTest::keyClick(form, Qt::Key_Escape);
            QTRY_VERIFY(!themeMenu->property("visible").toBool());
            for (int i = 0; i < tabs.size(); ++i) {
                QVERIFY(clickItem(root, tabs[i]));
                QCOMPARE(int(vm->page()), i);
                QCOMPARE(bool(pageItem(root, "lookupUnderline")), i == 2);
                QCOMPARE(bool(pageItem(root, "display.historyLimit")), i == 0);
                QVERIFY(!root->findChild<QQuickItem*>("mainText"));
                QVERIFY(!root->findChild<QQuickItem*>("appearanceSample"));
                QVERIFY(!app.ocr().ocrMode());
                capture(*form, names[i] + "-" + theme);
                if (i == 0) {
                    for (const auto section : {"segmentationSection", "typeSection", "colorSection", "effectsSection"}) {
                        QVERIFY(click(section));
                        if (screenshots) {
                            QTest::qWait(80);
                            auto* header = pageItem(root, section);
                            QVERIFY(header);
                            const qreal bottom = viewport->property("contentHeight").toReal() - viewport->height();
                            const qreal y = header->mapToItem(viewport, QPointF()).y() - 12;
                            viewport->setProperty("contentY", qBound(0., y, qMax(0., bottom)));
                            capture(*form, QString::fromLatin1(section) + "-" + theme);
                        }
                        QVERIFY(click(section));
                        viewport->setProperty("contentY", 0);
                    }
                    for (const QString cloud : {QStringLiteral("cloudFile"), QStringLiteral("cloudRealtime")}) {
                        vm->setRoute(cloud);
                        QTRY_VERIFY(save->isEnabled() && save->isVisible());
                        capture(*form, cloud + "-" + theme);
                    }
                    vm->reset();
                }
            }
            QVERIFY(click("livePage"));
            form->showMinimized();
            QTRY_COMPARE(form->visibility(), QWindow::Minimized);
            QTRY_VERIFY(app.overlay().isExposed());
            capture(app.overlay(), "desktop-" + theme);
            QCOMPARE(openWorkbench(app), form);
            QTRY_COMPARE(form->visibility(), QWindow::Windowed);
            QTRY_VERIFY(form->isExposed());
        }

        // Exercise the actual desktop caption: editing the draft must not
        // change the overlay until the explicit save receives its receipt.
        auto* mainText = app.overlay().rootObject()->findChild<QQuickItem*>("mainText");
        QVERIFY(mainText);
        const auto textImage = [&]() {
            const auto image = app.overlay().grabWindow();
            const auto factor = image.devicePixelRatio();
            const auto box = mainText->mapRectToScene(mainText->boundingRect());
            return image.copy(QRectF(box.topLeft() * factor, box.size() * factor).toAlignedRect());
        };
        const auto plain = textImage();
        QVERIFY(!plain.isNull());
        vm->setOutlineWidth(2);
        QCOMPARE(app.snapshot().display.outlineWidth, 0.);
        QVERIFY(click("saveSettings"));
        QTRY_COMPARE(app.snapshot().display.outlineWidth, 2.);
        QTRY_VERIFY(textImage() != plain);
        QCOMPARE(textImage().size(), plain.size());
        const auto automatic = textImage();
        vm->setOutlineColor("#00FF00");
        QVERIFY(app.snapshot().display.outlineColor.empty());
        QCOMPARE(textImage(), automatic);
        QVERIFY(click("saveSettings"));
        QTRY_COMPARE(app.desktop().view().value("outlineColor").toString(), QStringLiteral("#00FF00"));
        QTRY_VERIFY(textImage() != automatic);
        QCOMPARE(textImage().size(), automatic.size());
        capture(app.overlay(), "voice-outline");

        const TurnKey lookupTurn{*app.snapshot().run, ++sequence};
        QVERIFY(app.inbox().publish(Open{lookupTurn, {1,16000,sequence}, "ja"}));
        QVERIFY(app.inbox().publish(Final{lookupTurn, {1,16000,sequence,sequence+1}, "山\r\n山"}));
        const auto original = QStringLiteral("山\r\n山");
        for (int pos : {0, 3}) {
            QTRY_COMPARE(app.desktop().wordAt(false, original, pos).value("begin16", -1).toInt(), pos);
        }
        app.desktop().command(DesktopViewModel::Previous);
        QTRY_COMPARE(app.desktop().view().value("preview").toString(), original);
        QTRY_COMPARE(app.desktop().wordAt(true, original, 3).value("begin16", -1).toInt(), 3);
        app.desktop().command(DesktopViewModel::Live);
        QTRY_VERIFY(!app.snapshot().captions.selected);

        for (const auto size : {QSize(720, 600), QSize(480, 480), form->minimumSize()}) {
            form->resize(size);
            QTRY_COMPARE(root->size(), QSizeF(size));
            for (int i = 0; i < tabs.size(); ++i) {
                QVERIFY(clickItem(root, tabs[i]));
                QTRY_VERIFY(viewport->width() > 0 && viewport->height() > 0);
                QTRY_VERIFY(viewport->property("contentWidth").toReal() <= viewport->width() + 1);
                capture(*form, names[i] + QStringLiteral("-%1x%2").arg(size.width()).arg(size.height()));
            }
        }

        store.submit({{"recognition.route", "cloudRealtime"}}, KeyEdit::Set, "fixture");
        QTRY_COMPARE(app.snapshot().route, Route::CloudRealtime);
        QVERIFY(click("livePage"));
        auto* retry = pageItem(root, "retryRecognition");
        QVERIFY(retry);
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
        vm->setHistoryLimit(17);
        QVERIFY(click("saveSettings"));
        QTRY_COMPARE(app.snapshot().display.historyLimit, 17u);
        QTRY_VERIFY(!save->isEnabled() && retry->isEnabled());
        QCOMPARE(app.snapshot().wait, WaitReason::CloudRetryExhausted);
        const auto savedRevision = app.snapshot().revision;
        vm->setFontSizePt(23);
        QVERIFY(click("retryRecognition"));
        QTRY_COMPARE(app.snapshot().phase, Phase::Running);
        QVERIFY(!retry->isVisible());
        QCOMPARE(app.snapshot().revision, savedRevision);
        QCOMPARE(app.snapshot().display.historyLimit, 17u);
        QVERIFY(vm->hasChanges());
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
        installWorkbench(app, store, nullptr, &app.ocr());
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        auto* form = openWorkbench(app);
        QVERIFY(form);
        QTRY_VERIFY(form->isExposed());
        auto* root = form->rootObject();
        auto* vm = root->property("vm").value<WorkbenchViewModel*>();
        QVERIFY(vm);
        QVERIFY(clickItem(root, "colorSection"));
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
        QTRY_COMPARE(vm->foreground(), QString("#123456"));
        QVERIFY(QMetaObject::invokeMethod(cancel, "click"));
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(vm->foreground(), original);
        QVERIFY(!vm->hasChanges());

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
        QTRY_COMPARE(screenPicker->size(), QSizeF(32, 32));
        QCOMPARE(hexInput->height(), 32.);
        QCOMPARE(cancel->property("height").toDouble(), accept->property("height").toDouble());
        QCOMPARE(cancel->property("width").toDouble(), accept->property("width").toDouble());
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
                QCOMPARE(vm->foreground(), expected.name().toUpper());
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
        QCOMPARE(vm->foreground(), original);
        QVERIFY(!vm->hasChanges());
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
        QCOMPARE(vm->foreground(), QString("#2468AC"));
        QVERIFY(QMetaObject::invokeMethod(button, "click"));
        QTRY_VERIFY(dialog->property("visible").toBool());
        QCOMPARE(dialog->property("selectedColor").value<QColor>(), QColor("#2468AC"));
        QVERIFY(dialog->setProperty("selectedColor", QColor("#CC5533")));
        QTest::keyClick(popup, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(vm->foreground(), QString("#2468AC"));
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
