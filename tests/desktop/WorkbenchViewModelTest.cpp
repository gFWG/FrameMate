#include "desktop/WorkbenchViewModel.h"
#include "desktop/AppComposition.h"
#include "desktop/DesktopViewModel.h"
#include "desktop/OcrController.h"
#include "resources/SettingsStore.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace myasr::desktop;
using myasr::resources::SettingsStore;

class WorkbenchViewModelTest : public QObject {
    Q_OBJECT
private slots:
    void restoreOcrAfterOpening() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        WorkbenchViewModel vm(app, store, nullptr, &app.ocr());
        vm.setActive(true);
        QCOMPARE(vm.page(), WorkbenchViewModel::Voice);

        // The tray can open the workbench before startup restores the saved mode.
        app.ocr().restore(true);
        QVERIFY(vm.ocrMode());
        QCOMPARE(vm.page(), WorkbenchViewModel::Ocr);
        vm.setPage(WorkbenchViewModel::Dictionary);
        app.ocr().refreshWindows();
        QCOMPARE(vm.page(), WorkbenchViewModel::Dictionary);
        app.ocr().setOcrMode(false);
        QCOMPARE(vm.page(), WorkbenchViewModel::Voice);
    }

    void pageAndRouteDrafts() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        WorkbenchViewModel vm(app, store, nullptr, &app.ocr());
        vm.setActive(true);
        store.load();
        QTRY_VERIFY(vm.ready() && app.snapshot().loaded);
        QCOMPARE(vm.page(), WorkbenchViewModel::Voice);
        QCOMPARE(vm.historyLimit(), 10);
        QSignalSpy history(&vm, &WorkbenchViewModel::historyLimitChanged);
        vm.setHistoryLimit(10);
        QCOMPARE(history.count(), 0);
        QVERIFY(!vm.hasChanges());

        vm.setHistoryLimit(50);
        vm.setFontSizePt(22);
        vm.setEndSilenceMs(455);
        vm.setRoute("cloudRealtime");
        vm.setVadEnabled(false);
        vm.setFixedWindowMs(4400);
        vm.setModelId("gpt-realtime-whisper");
        QVERIFY(vm.routeEdited());
        QVERIFY(vm.languages().contains("ja"));
        vm.setRoute("local");
        QVERIFY(!vm.installed());
        QCOMPARE(vm.endSilenceMs(), 455);
        QVERIFY(vm.vadEnabled());

        vm.setPage(WorkbenchViewModel::Ocr);
        QVERIFY(!app.ocr().ocrMode());
        QCOMPARE(vm.fontSizePt(), 20.);
        vm.setFontSizePt(24);
        vm.setPage(WorkbenchViewModel::Dictionary);
        vm.setLookupUnderline(false);
        vm.setPage(WorkbenchViewModel::Voice);
        QCOMPARE(vm.fontSizePt(), 22.);
        QCOMPARE(history.count(), 1);

        store.saveMode("ocr");
        QTRY_COMPARE(store.pending(), 0);
        QCOMPARE(store.values()["display.historyLimit"].toInt(), 10);
        QVERIFY(vm.hasChanges());
        QSignalSpy commits(&store, &SettingsStore::saved);
        vm.saveAll();
        QTRY_COMPARE(commits.count(), 1);
        QCOMPARE(store.values()["display.historyLimit"].toInt(), 50);
        QCOMPARE(store.values()["display.fontSizePt"].toDouble(), 22.);
        QCOMPARE(store.values()["ocr.fontSizePt"].toDouble(), 24.);
        QCOMPARE(store.values()["display.lookupUnderline"].toBool(), false);
        QCOMPARE(store.values()["segmentation.local.endSilenceMs"].toInt(), 455);
        QCOMPARE(store.values()["segmentation.cloudRealtime.fixedWindowMs"].toInt(), 4400);
        QVERIFY(!vm.hasChanges());
        QVERIFY(!vm.routeEdited());
    }

    void changesDuringSave() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        WorkbenchViewModel vm(app, store, nullptr, nullptr);
        vm.setActive(true);
        vm.setHistoryLimit(17);
        vm.setKey("fixture");
        vm.saveAll();
        QVERIFY(vm.saving());
        vm.setHistoryLimit(10); // back to the original value before receipt
        vm.clearKey();
        vm.setPage(WorkbenchViewModel::Ocr);
        vm.setShadow(false);
        QTRY_VERIFY(!vm.saving());
        QCOMPARE(vm.historyLimit(), 10);
        QCOMPARE(store.values()["display.historyLimit"].toInt(), 17);
        QVERIFY(vm.hasKey());
        QCOMPARE(vm.keyIntent(), QStringLiteral("clear"));
        QVERIFY(vm.hasChanges());

        vm.saveAll();
        vm.setActive(false);
        QVERIFY(!vm.hasChanges());
        QTRY_COMPARE(store.pending(), 0);
        vm.setActive(true);
        QVERIFY(!vm.hasKey());
        QCOMPARE(vm.page(), WorkbenchViewModel::Ocr);
        QVERIFY(!vm.shadow());
        QCOMPARE(vm.historyLimit(), 10);
        QCOMPARE(vm.keyIntent(), QStringLiteral("keep"));
        QVERIFY(!vm.hasChanges());
    }

    void minimizeAndClose() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        WorkbenchViewModel vm(app, store, nullptr, &app.ocr());
        vm.setActive(true);
        QSignalSpy themes(&app.desktop(), &DesktopViewModel::themePreviewRequested);
        QSignalSpy saves(&store, &SettingsStore::saved);
        vm.setTheme("dark");
        QVERIFY(vm.dark());
        QVERIFY(!vm.hasChanges());
        QVERIFY(!vm.saving());
        vm.setKey("fixture");
        vm.setPage(WorkbenchViewModel::Dictionary);
        vm.setMinimized(true);
        vm.setMinimized(false);
        QVERIFY(vm.active());
        QCOMPARE(vm.theme(), QStringLiteral("dark"));
        QCOMPARE(vm.keyIntent(), QStringLiteral("set"));
        QVERIFY(vm.hasChanges());
        vm.setActive(false);
        QVERIFY(!vm.active());
        QCOMPARE(vm.keyIntent(), QStringLiteral("keep"));
        QCOMPARE(vm.theme(), QStringLiteral("dark"));
        QVERIFY(!vm.hasChanges());
        QTRY_COMPARE(store.pending(), 0);
        QCOMPARE(store.values().value("display.theme").toString(), QStringLiteral("dark"));
        QCOMPARE(saves.count(), 0);
        QCOMPARE(themes.count(), 2);
        QVERIFY(themes.last().at(0).toString().isEmpty());
        vm.setActive(true);
        QCOMPARE(vm.page(), WorkbenchViewModel::Dictionary);
        QVERIFY(vm.dark());
        QVERIFY(!vm.hasChanges());
        QVERIFY(!store.hasKey());
    }

    void themeWriteFailureAndRetry() {
        QTemporaryDir dir;
        const auto path = dir.filePath("settings.json");
        AppComposition app;
        SettingsStore store(app, path);
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        WorkbenchViewModel vm(app, store, nullptr, nullptr);
        vm.setActive(true);
        QVERIFY(QDir().mkdir(path));
        vm.setTheme("dark");
        QTRY_COMPARE(vm.themeProblem(), QStringLiteral("主题未记住，请重新选择"));
        QVERIFY(vm.dark());
        QVERIFY(!vm.hasChanges());
        QVERIFY(vm.problem().isEmpty());
        vm.setHistoryLimit(19);
        vm.saveAll();
        QTRY_COMPARE(vm.problem(), QStringLiteral("保存失败，请重试"));
        QVERIFY(vm.hasChanges());
        QVERIFY(!vm.themeProblem().isEmpty());
        QCOMPARE(vm.historyLimit(), 19);

        QVERIFY(QDir().rmdir(path));
        vm.setTheme("dark");
        QTRY_COMPARE(store.pending(), 0);
        QCOMPARE(store.values().value("display.theme").toString(), QStringLiteral("dark"));
        QCOMPARE(store.values().value("display.historyLimit").toInt(), 10);
        QVERIFY(vm.themeProblem().isEmpty());
        QVERIFY(vm.hasChanges());

        vm.setTheme("light");
        vm.saveAll();
        vm.setTheme("system");
        QTRY_COMPARE(store.pending(), 0);
        QCOMPARE(store.values().value("display.theme").toString(), QStringLiteral("system"));
        QCOMPARE(store.values().value("display.historyLimit").toInt(), 19);
        QCOMPARE(vm.theme(), QStringLiteral("system"));
        QVERIFY(!vm.hasChanges());
    }

    void displayUpdateFiltering() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        WorkbenchViewModel vm(app, store, nullptr, nullptr);
        vm.setActive(true);
        auto state = app.snapshot();
        app.desktop().refresh(state);
        QSignalSpy status(&app.desktop(), &DesktopViewModel::workbenchStatusChanged);
        QSignalSpy device(&vm, &WorkbenchViewModel::deviceChanged);
        state.captions.main.emplace();
        state.captions.main->text = "新しい字幕";
        app.desktop().refresh(state);
        QCOMPARE(status.count(), 0);
        vm.setMinimized(true);
        state.endpointName = "Device B";
        app.desktop().refresh(state);
        QCOMPARE(status.count(), 1);
        QCOMPARE(device.count(), 0);
        vm.setMinimized(false);
        QCOMPARE(vm.device(), QStringLiteral("Device B"));
        QCOMPARE(device.count(), 1);
        vm.setActive(false);
        state.endpointName = "Device C";
        app.desktop().refresh(state);
        QCOMPARE(device.count(), 1);
        vm.setActive(true);
        QCOMPARE(vm.device(), QStringLiteral("Device C"));
        QCOMPARE(device.count(), 2);
        state.visible = true;
        state.phase = Phase::Waiting;
        state.wait = WaitReason::Endpoint;
        app.desktop().refresh(state);
        QVERIFY(vm.notice().contains(QStringLiteral("播放设备")));
        QCOMPARE(vm.voiceStatus(), QStringLiteral("等待设备"));
    }

    void styleDefaultsAreIndependent() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        WorkbenchViewModel vm(app, store, nullptr, nullptr);
        vm.setActive(true);
        const auto family = vm.fontFamily();
        vm.setFontFamily("Meiryo");
        vm.setFontFamily(family);
        QVERIFY(!vm.hasChanges());
        vm.setBackgroundOpacity(0.1);
        QVERIFY(vm.lowContrast());
        vm.restoreContrast();
        QVERIFY(!vm.lowContrast());
        vm.setSecondaryFontSizePt(15);
        vm.setPage(WorkbenchViewModel::Ocr);
        vm.setLetterSpacing(1.5);
        vm.setPage(WorkbenchViewModel::Voice);
        vm.restoreStyle();
        QCOMPARE(vm.secondaryFontSizePt(), 14.);
        QCOMPARE(vm.backgroundOpacity(), 0.92);
        vm.setPage(WorkbenchViewModel::Ocr);
        QCOMPARE(vm.letterSpacing(), 1.5);
        vm.restoreStyle();
        QVERIFY(!vm.hasChanges());
    }

    void validationAndRepair() {
        QTemporaryDir dir;
        QFile file(dir.filePath("settings.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{");
        file.close();
        AppComposition app;
        SettingsStore store(app, file.fileName());
        store.load();
        QTRY_VERIFY(store.ready() && store.needsRepair());
        WorkbenchViewModel vm(app, store, nullptr, &app.ocr());
        vm.setActive(true);
        QVERIFY(!vm.canStart());
        vm.setHistoryLimit(1);
        vm.saveAll();
        QCOMPARE(store.pending(), 0);
        vm.setRepairConfirmed(true);
        vm.setHistoryLimit(51);
        vm.saveAll();
        QTRY_COMPARE(store.pending(), 0);
        QVERIFY(vm.needsRepair());
        QVERIFY(!vm.problem().isEmpty());
        QVERIFY(vm.hasChanges());
        vm.setHistoryLimit(1);
        vm.saveAll();
        QTRY_COMPARE(store.pending(), 0);
        QVERIFY(vm.canStart());
        QVERIFY(!vm.repairConfirmed());
        QVERIFY(!vm.hasChanges());
        QCOMPARE(store.values()["display.historyLimit"].toInt(), 1);
    }
};

QTEST_MAIN(WorkbenchViewModelTest)
#include "WorkbenchViewModelTest.moc"
