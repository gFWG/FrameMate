// Exercise the private scheduler with an injected engine and no native capture.
#include "desktop/OcrController.cpp"

#include <QtTest>
#include <atomic>
#include <stdexcept>

namespace myasr::desktop {
namespace {
QImage frame(Qt::GlobalColor color) {
    QImage image(120, 70, QImage::Format_RGB32);
    image.fill(color);
    return image;
}

ocr::Page candidate(QSize size) {
    ocr::Page page;
    page.patch = QImage(size, QImage::Format_ARGB32_Premultiplied);
    page.patch.fill(Qt::black);
    page.rows.push_back({QRect(20, 20, 68, 20), QStringLiteral("川川川")});
    page.inkColor = Qt::white;
    page.diagnostics.reason = "ok";
    return page;
}

class ReplayEngine final : public ocr::Engine {
public:
    QString recognitionError;
    bool throwOnRepaint{};
    bool emptyPatch{};
    std::atomic<int> padded{}, unpadded{};

    ocr::Page recognize(const QImage& image, bool usePadded) override {
        if (usePadded) {
            ++padded;
            return candidate(image.size());
        }
        ++unpadded;
        ocr::Page result;
        result.diagnostics.reason = recognitionError.isEmpty() ? "empty" : recognitionError;
        return result;
    }

    QImage repaint(const QImage& image, const QImage&) override {
        if (throwOnRepaint) throw std::runtime_error("repaint fixture");
        if (emptyPatch) return {};
        auto patch = candidate(image.size()).patch;
        patch.fill(Qt::red);
        return patch;
    }
};
}

class OcrControllerReplay : public QObject {
    Q_OBJECT

    static ReplayEngine& start(OcrController& controller, std::unique_ptr<ReplayEngine> engine) {
        auto& state = *controller.d;
        state.active = true;
        state.latest = frame(Qt::black);
        state.gate.beginRun();
        auto& replay = *engine;
        state.startWorker(std::move(engine));
        return replay;
    }

private slots:
    void pausesOnRecognitionFailure_data() {
        QTest::addColumn<QString>("reason");
        QTest::newRow("unavailable") << QStringLiteral("engine_unavailable");
        QTest::newRow("failed") << QStringLiteral("recognition_failed");
    }

    void pausesOnRecognitionFailure() {
        QFETCH(QString, reason);
        DesktopViewModel desktop;
        OcrController controller(desktop);
        auto engine = std::make_unique<ReplayEngine>();
        engine->recognitionError = reason;
        auto& replay = start(controller, std::move(engine));
        auto& state = *controller.d;
        state.gate.requestFollowUp(Clock::now(), 0ms);
        state.schedule();
        QTRY_VERIFY(controller.paused());
        QCOMPARE(controller.status(), QStringLiteral("OCR 引擎或模型不可用，请检查程序文件后继续"));
        QVERIFY(!state.active && !state.timer.isActive() && !state.gate.deadline());
        const auto& logs = controller.logStore().entries();
        QCOMPARE(logs.size(), size_t(1));
        QCOMPARE(logs.front().level, QStringLiteral("error"));
        QCOMPARE(logs.front().reason, reason);
        QCOMPARE(replay.unpadded.load(), 1);
    }

    void confirmsWithPaddedDetection() {
        DesktopViewModel desktop;
        OcrController controller(desktop);
        auto& replay = start(controller, std::make_unique<ReplayEngine>());
        auto& state = *controller.d;
        desktop.refresh({});
        state.overlay = std::make_unique<OcrOverlayWindow>(desktop);
        const auto now = Clock::now();
        state.gate.observe(now, true);
        QVERIFY(state.gate.refresh(now));
        state.pendingUpdate = OcrUpdate::Refresh;
        state.refreshFallbackPending = true;
        state.schedule();
        QTRY_VERIFY(replay.padded.load() >= 2 && !state.busy);
        QCOMPARE(replay.unpadded.load(), 1);
        QCOMPARE(replay.padded.load(), 2);
        QVERIFY(!state.pending);
        QCOMPARE(state.page.rows.size(), size_t(1));
    }

    void sameTextAtDifferentPositionsReplacesLayout_data() {
        QTest::addColumn<int>("displayedY");
        QTest::addColumn<int>("incomingY");
        QTest::newRow("upper to lower") << 20 << 44;
        QTest::newRow("lower to upper") << 44 << 20;
    }

    void sameTextAtDifferentPositionsReplacesLayout() {
        QFETCH(int, displayedY);
        QFETCH(int, incomingY);
        DesktopViewModel desktop;
        OcrController controller(desktop);
        auto& state = *controller.d;
        desktop.refresh({});
        state.overlay = std::make_unique<OcrOverlayWindow>(desktop);
        state.latest = frame(Qt::black);
        state.page = candidate(state.latest.size());
        state.page.rows.front().ink.moveTop(displayedY);
        state.overlay->setPage(state.page, {}, OcrUpdate::Dialogue);
        QVERIFY(state.overlay->hasLayout());

        const Gate::Ticket ticket{};
        auto result = candidate(state.latest.size());
        result.rows.front().ink.moveTop(displayedY);
        result.patch.fill(Qt::blue);
        state.recognizePage(result, state.latest, ticket);
        QVERIFY(!state.pending);
        QCOMPARE(state.page.patch.pixelColor(0, 0), QColor(Qt::blue));

        result.rows.front().ink.moveTop(incomingY);
        result.patch.fill(Qt::red);
        state.recognizePage(result, state.latest, ticket);
        QVERIFY(state.pending);
        QCOMPARE(state.pending->page.rows.front().ink, result.rows.front().ink);
        QCOMPARE(state.pending->page.patch.pixelColor(0, 0), QColor(Qt::red));
        QCOMPARE(state.page.rows.front().ink.top(), displayedY);
        QCOMPARE(state.page.patch.pixelColor(0, 0), QColor(Qt::blue));
    }

    void repaintCompletion_data() {
        QTest::addColumn<bool>("throws");
        QTest::addColumn<bool>("emptyPatch");
        QTest::newRow("exception") << true << false;
        QTest::newRow("null patch") << false << true;
        QTest::newRow("valid patch") << false << false;
    }

    void repaintCompletion() {
        QFETCH(bool, throws);
        QFETCH(bool, emptyPatch);
        DesktopViewModel desktop;
        OcrController controller(desktop);
        auto engine = std::make_unique<ReplayEngine>();
        engine->throwOnRepaint = throws;
        engine->emptyPatch = emptyPatch;
        start(controller, std::move(engine));
        auto& state = *controller.d;
        desktop.refresh({});
        state.overlay = std::make_unique<OcrOverlayWindow>(desktop);
        state.source = frame(Qt::gray);
        state.page = candidate(state.latest.size());
        state.ink = ocr::InkPattern(state.source, state.page);
        state.overlay->setPage(state.page, {}, OcrUpdate::Dialogue);
        QVERIFY(state.overlay->hasLayout());
        state.offset = QPoint(3, 1);
        state.schedule();
        QVERIFY(state.busy);
        QTRY_VERIFY(!state.busy);
        QCOMPARE(controller.paused(), throws);
        if (throws || emptyPatch) {
            QVERIFY(state.source.isNull() && state.applied.isNull());
            QVERIFY(state.page.patch.isNull() && !state.overlay->hasLayout());
            const auto& logs = controller.logStore().entries();
            QCOMPARE(logs.size(), size_t(1));
            QCOMPARE(logs.front().reason, QStringLiteral("repair_failed"));
        } else {
            QCOMPARE(state.source, state.latest);
            QCOMPARE(state.applied, QPoint(3, 1));
            QCOMPARE(state.page.patch.pixelColor(0, 0), QColor(Qt::red));
            QVERIFY(controller.logStore().entries().empty());
        }
    }
};
}

QTEST_MAIN(myasr::desktop::OcrControllerReplay)
#include "ControllerReplay.moc"
