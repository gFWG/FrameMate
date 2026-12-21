#include "desktop/WorkbenchViewModel.h"
#include "desktop/AppComposition.h"
#include "desktop/DesktopViewModel.h"
#include "desktop/OcrController.h"
#include "desktop/WorkbenchWindow.h"
#include "resources/SettingsStore.h"

#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QQuickItem>
#include <QTemporaryDir>
#include <QtTest>

using namespace myasr::desktop;
using myasr::resources::SettingsStore;

class WorkbenchViewModelTest : public QObject {
    Q_OBJECT
public:
    static void initMain() {
        // Exercise copyLogs with a clipboard local to the test process.
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }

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

    void logsAreIndependentOfSettings() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        auto& logs = app.ocr().logStore();
        WorkbenchViewModel vm(app, store, nullptr, &app.ocr());
        auto* model = vm.logModel();
        QSignalSpy countsChanged(&vm, &WorkbenchViewModel::logCountsChanged);
        QSignalSpy modelReset(model, &QAbstractItemModel::modelReset);
        QSignalSpy rowsInserted(model, &QAbstractItemModel::rowsInserted);
        QSignalSpy dataChanged(model, &QAbstractItemModel::dataChanged);
        const auto roles = model->roleNames();
        const auto rows = [&] {
            QVariantList result;
            for (int i = 0; i < model->rowCount(); ++i) {
                QVariantMap row;
                for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
                    row.insert(QString::fromLatin1(it.value()), model->data(model->index(i, 0), it.key()));
                }
                result.append(row);
            }
            return result;
        };
        QSignalSpy messageChanged(&vm, &WorkbenchViewModel::ocrMessageChanged);

        logs.setDirectory(dir.filePath("logs"));
        const auto today = QDate::currentDate();
        const QDateTime yesterday(today.addDays(-1), QTime(12, 34, 56));
        const QDateTime latest(today, QTime(0, 0, 3));
        logs.record({yesterday.toMSecsSinceEpoch(), "info", "ocr", "ok"});
        QCOMPARE(countsChanged.count(), 0);
        QCOMPARE(modelReset.count(), 0);
        QCOMPARE(vm.logTotalCount(), 0);

        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);
        vm.setActive(true);
        QCOMPARE(vm.logTotalCount(), 1);
        QCOMPARE(modelReset.count(), 1);
        modelReset.clear();
        QCOMPARE(vm.logFilter(), QStringLiteral("all"));
        QVERIFY(vm.hasLogDirectory());
        const auto ocrMessage = vm.ocrMessage();
        messageChanged.clear();

        vm.setHistoryLimit(27);
        vm.setFontSizePt(22);
        vm.setPage(WorkbenchViewModel::Ocr);
        vm.setFontSizePt(24);
        vm.setPage(WorkbenchViewModel::Logs);
        QCOMPARE(vm.page(), WorkbenchViewModel::Logs);
        QCOMPARE(vm.fontSizePt(), 24.);
        QVERIFY(vm.hasChanges());

        logs.record({latest.addSecs(-2).toMSecsSinceEpoch(), "warning", "ocr", "partial_kept"});
        logs.record({latest.addSecs(-1).toMSecsSinceEpoch(), "warning", "capture", "capture_recover"});
        const QString detail = "roi=480x160 detected=0 kept=0 skipped=0 reasons=- detMin=0.000 recMin=0.000 elapsedMs=";
        logs.record({latest.toMSecsSinceEpoch(), "error", "ocr", "recognition_failed", {}, detail + "21"});
        QCOMPARE(rowsInserted.count(), 3);
        for (const auto& insert : rowsInserted) {
            QCOMPARE(insert.at(1).toInt(), 0);
            QCOMPARE(insert.at(2).toInt(), 0);
        }
        const QPersistentModelIndex newest(model->index(0, 0));
        logs.record({latest.addSecs(1).toMSecsSinceEpoch(), "error", "ocr", "recognition_failed", {}, detail + "25"});
        QCOMPARE(modelReset.count(), 0);
        QCOMPARE(rowsInserted.count(), 3);
        QCOMPARE(dataChanged.count(), 1);
        QCOMPARE(qvariant_cast<QModelIndex>(dataChanged.first().at(0)), model->index(0, 0));
        QCOMPARE(qvariant_cast<QModelIndex>(dataChanged.first().at(1)), model->index(0, 0));
        QVERIFY(newest.isValid());
        QCOMPARE(vm.filteredLogCount(), 4);
        QCOMPARE(vm.logTotalCount(), 4);
        QCOMPARE(vm.logIssueCount(), 3);

        const auto all = rows();
        const auto error = all.at(0).toMap();
        const auto capture = all.at(1).toMap();
        const auto warning = all.at(2).toMap();
        const auto info = all.at(3).toMap();
        QCOMPARE(error.value("timestamp").toString(), QStringLiteral("00:00:04"));
        QCOMPARE(error.value("level").toString(), QStringLiteral("error"));
        QCOMPARE(error.value("category").toString(), QStringLiteral("ocr"));
        QCOMPARE(error.value("reason").toString(), QStringLiteral("recognition_failed"));
        QCOMPARE(error.value("summary").toString(), QStringLiteral("识别过程失败"));
        QCOMPARE(error.value("detail").toString(), detail + "25");
        QCOMPARE(error.value("repeatCount").toInt(), 2);
        QCOMPARE(capture.value("reason").toString(), QStringLiteral("capture_recover"));
        QCOMPARE(warning.value("reason").toString(), QStringLiteral("partial_kept"));
        QCOMPARE(info.value("reason").toString(), QStringLiteral("ok"));
        QCOMPARE(info.value("timestamp").toString(), yesterday.toString("MM-dd HH:mm:ss"));

        vm.setLogFilter("issues");
        QCOMPARE(rows(), all.mid(0, 3));
        QCOMPARE(vm.filteredLogCount(), 3);
        vm.setLogFilter("ocr");
        QCOMPARE(rows(), (QVariantList{error, warning, info}));
        QCOMPARE(modelReset.count(), 2);
        QCOMPARE(vm.logTotalCount(), 4);
        QCOMPARE(vm.logIssueCount(), 3);
        vm.setLogFilter("unknown");
        QCOMPARE(vm.logFilter(), QStringLiteral("ocr"));

        auto* clipboard = QGuiApplication::clipboard();
        vm.copyLogs();
        QCOMPARE(clipboard->text(), logs.formatPlainText("ocr"));
        QVERIFY(!clipboard->text().isEmpty());

        vm.setLogFilter("all");
        QCOMPARE(rows(), all);
        vm.setMinimized(true);
        countsChanged.clear();
        modelReset.clear();
        rowsInserted.clear();
        logs.record({latest.addSecs(2).toMSecsSinceEpoch(), "info", "refresh", "refresh_requested"});
        QCOMPARE(countsChanged.count(), 0);
        QCOMPARE(vm.logTotalCount(), 4);
        vm.setMinimized(false);
        QCOMPARE(countsChanged.count(), 1);
        QCOMPARE(rowsInserted.count(), 1);
        QCOMPARE(modelReset.count(), 0);
        QCOMPARE(vm.logTotalCount(), 5);

        vm.clearLogs();
        QVERIFY(logs.entries().empty());
        QCOMPARE(vm.filteredLogCount(), 0);
        QCOMPARE(modelReset.count(), 1);
        QCOMPARE(vm.logTotalCount(), 0);
        QCOMPARE(vm.logIssueCount(), 0);
        QVERIFY(vm.hasLogDirectory());
        QCOMPARE(vm.ocrMessage(), ocrMessage);
        QCOMPARE(messageChanged.count(), 0);
        QVERIFY(vm.hasChanges());
        QCOMPARE(vm.historyLimit(), 27);
        vm.setPage(WorkbenchViewModel::Voice);
        QCOMPARE(vm.fontSizePt(), 22.);
        vm.setPage(WorkbenchViewModel::Ocr);
        QCOMPARE(vm.fontSizePt(), 24.);
        vm.reset();
        QVERIFY(!vm.hasChanges());
        vm.setPage(WorkbenchViewModel::Logs);
        vm.setLogFilter("issues");
        QVERIFY(!vm.hasChanges());
    }

    void logModelEvictsOnlyMatchingRows() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        WorkbenchViewModel vm(app, store, nullptr, &app.ocr());
        auto& logs = app.ocr().logStore();
        logs.record({1, "warning", "ocr", "partial_kept"});
        logs.record({2, "info", "refresh", "refresh_requested"});
        for (int i = 2; i < 500; ++i) {
            logs.record({i + 1, "warning", "ocr", i % 2 ? "partial_kept" : "empty"});
        }
        vm.setActive(true);
        vm.setLogFilter("ocr");
        auto* model = vm.logModel();
        QCOMPARE(model->rowCount(), 499);
        QSignalSpy modelReset(model, &QAbstractItemModel::modelReset);
        QSignalSpy rowsInserted(model, &QAbstractItemModel::rowsInserted);
        QSignalSpy rowsRemoved(model, &QAbstractItemModel::rowsRemoved);
        const QPersistentModelIndex newest(model->index(0, 0));

        logs.record({501, "info", "refresh", "refresh_requested"});
        QCOMPARE(model->rowCount(), 498);
        QCOMPARE(rowsRemoved.count(), 1);
        QCOMPARE(rowsRemoved.first().at(1).toInt(), 498);
        QCOMPARE(rowsRemoved.first().at(2).toInt(), 498);
        QCOMPARE(rowsInserted.count(), 0);
        QCOMPARE(newest.row(), 0);

        logs.record({502, "error", "ocr", "recognition_failed"});
        QCOMPARE(model->rowCount(), 499);
        QCOMPARE(rowsRemoved.count(), 1);
        QCOMPARE(rowsInserted.count(), 1);
        QCOMPARE(rowsInserted.first().at(1).toInt(), 0);
        QCOMPARE(rowsInserted.first().at(2).toInt(), 0);
        QCOMPARE(newest.row(), 1);
        QCOMPARE(modelReset.count(), 0);
        QCOMPARE(vm.logTotalCount(), 500);
        QCOMPARE(vm.logIssueCount(), 499);
    }

    void logsTabInCompactWorkbench() {
        QTemporaryDir dir;
        AppComposition app;
        SettingsStore store(app, dir.filePath("settings.json"));
        installWorkbench(app, store, nullptr, &app.ocr());
        store.load();
        QTRY_VERIFY(store.ready() && app.snapshot().loaded);

        QTest::failOnWarning(QRegularExpression(R"(\.qml:)"));
        app.desktop().command(DesktopViewModel::Settings);
        QQuickView* form = nullptr;
        for (auto* window : QGuiApplication::topLevelWindows()) {
            auto* view = qobject_cast<QQuickView*>(window);
            if (view && view->rootObject() && view->rootObject()->objectName() == "workbench") {
                form = view;
                break;
            }
        }
        QVERIFY(form);
        form->resize(form->minimumSize());
        auto* root = form->rootObject();
        auto* tab = root->findChild<QQuickItem*>("logsPage");
        auto* theme = root->findChild<QQuickItem*>("themeChoice");
        QVERIFY(tab && theme);
        QVERIFY(QMetaObject::invokeMethod(tab, "click"));
        QTRY_VERIFY(root->findChild<QQuickItem*>("logsContent"));
        QTRY_COMPARE(tab->y(), theme->y());
        QTRY_VERIFY(theme->mapToItem(root, {theme->width(), 0}).x() <= root->width());

        auto* page = root->findChild<QQuickItem*>("logsContent");
        auto* copy = page->findChild<QQuickItem*>("copyLogs");
        auto* open = page->findChild<QQuickItem*>("openLogDir");
        auto* clear = page->findChild<QQuickItem*>("clearLogs");
        auto* problem = page->findChild<QQuickItem*>("logProblem");
        QVERIFY(copy && open && clear && problem);
        QVERIFY(!copy->isEnabled());
        QVERIFY(!clear->isEnabled());
        QVERIFY(!open->isVisible());
        const auto logDirectory = dir.filePath("logs");
        const auto blockedLog = dir.filePath("logs/ocr-events.jsonl");
        QVERIFY(QDir().mkpath(blockedLog));
        app.ocr().logStore().setDirectory(logDirectory);
        app.ocr().logStore().record({0, "warning", "ocr", "partial_kept", {}, "roi=480x160"});
        QTRY_VERIFY(open->isVisible() && copy->isEnabled() && clear->isEnabled());
        QTRY_VERIFY(clear->mapToItem(page, {clear->width(), 0}).x() <= page->width());
        QVERIFY(QMetaObject::invokeMethod(clear, "click"));
        QTRY_VERIFY(problem->isVisible() && !copy->isEnabled() && clear->isEnabled());
        QVERIFY(QDir().rmdir(blockedLog));
        QVERIFY(QMetaObject::invokeMethod(clear, "click"));
        QTRY_VERIFY(!problem->isVisible() && !clear->isEnabled());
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
