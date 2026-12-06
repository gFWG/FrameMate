#include "desktop/PackageCheck.h"
#include "desktop/AppRuntime.h"
#include "desktop/DesktopViewModel.h"
#include "lexicon/Tokenizer.h"
#include "lexicon/VocabularyIndex.h"
#include "audio/Segmenter.h"
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QNetworkInformation>
#include <QQmlContext>
#include <QQuickItem>
#include <QSGRendererInterface>
#include <QTimer>
#include <array>
#include <windows.h>
#include <shellapi.h>

namespace myasr::desktop {
namespace {
bool waitUntil(const std::function<bool()>& condition) {
    QElapsedTimer deadline;
    deadline.start();
    while (!condition() && deadline.elapsed() < 7000) {
        QEventLoop events;
        QTimer::singleShot(20, &events, &QEventLoop::quit);
        events.exec();
    }
    return condition();
}

bool trayRegistered() {
    DWORD process = 0;
    for (auto candidate = FindWindowExW(nullptr, nullptr, L"MyASR.TrayWindow", L"MyASR"); candidate; candidate =
            FindWindowExW(nullptr, candidate, L"MyASR.TrayWindow", L"MyASR")) {
        GetWindowThreadProcessId(candidate, &process);
        if (process != GetCurrentProcessId()) continue;
        NOTIFYICONIDENTIFIER icon{sizeof(icon), candidate, 1};
        RECT rectangle{};
        return SUCCEEDED(Shell_NotifyIconGetRect(&icon, &rectangle));
    }
    return false;
}
}

int checkPackage(AppRuntime& runtime, bool software) {
    // The caller supplies a fresh profile. Starting here follows the same
    // model, tray, overlay and settings paths as an ordinary first launch.
    auto& overlay = runtime.app().overlay();
    bool rendered = false;
    QObject connections;
    QObject::connect(&overlay, &QQuickWindow::frameSwapped, &connections,
                     [&] { rendered = true; }, Qt::QueuedConnection);
    if (!runtime.start()) return 10;
    if (!waitUntil([&] { return rendered && runtime.settings().ready() && runtime.models()->ready(); })) return 11;
    const auto expected = software ? QSGRendererInterface::Software : QSGRendererInterface::Direct3D11;
    if (overlay.rendererInterface()->graphicsApi() != expected || !overlay.rootObject() ||
        !overlay.rootObject()->findChild<QQuickItem*>("mainPane")) return 12;
    auto* desktop = overlay.rootContext()->contextProperty("desktop").value<DesktopViewModel*>();
    if (!desktop) return 14;
    QQuickView* settings = nullptr;
    for (auto* window : QGuiApplication::allWindows()) {
        auto* candidate = qobject_cast<QQuickView*>(window);
        if (candidate && candidate->rootObject() &&
            candidate->rootObject()->objectName() == QStringLiteral("workbench")) {
            settings = candidate;
            break;
        }
    }
    if (!settings || settings->isVisible()) return 15;
    bool settingsRendered = false;
    QObject::connect(settings, &QQuickWindow::frameSwapped, &connections,
                     [&] { settingsRendered = true; }, Qt::QueuedConnection);
    desktop->command(DesktopViewModel::Settings);
    if (!waitUntil([&] { return settingsRendered && settings->isExposed(); })) return 21;
    auto* recognition = settings->rootObject()->findChild<QQuickItem*>("recognitionPage");
    if (!recognition || !QMetaObject::invokeMethod(recognition, "click")) return 25;
    const auto* download = settings->rootObject()->findChild<QQuickItem*>("downloadModel");
    if (!download) return 22;
    if (!download->isVisible()) return 23;
    if (!download->isEnabled()) return 24;
    const auto* network = QNetworkInformation::instance();
    if (!network || network->backendName() != QStringLiteral("networklistmanager")) return 16;
    const QDir app(QCoreApplication::applicationDirPath());
    QString error;
    const auto index = lexicon::VocabularyIndex::load(app.filePath("resources/vocabulary.csv"), error);
    if (!index || index->records() != 8293 || index->lemmas() != 8049 || index->emptyDefinitions() != 48) return 17;
    const auto cat = lexicon::Tokenizer(app.filePath("resources/unidic")).analyze("猫", *index);
    if (!cat.resourceError.isEmpty() || cat.spans.size() != 1) return 18;
    const auto* word = index->byId(cat.spans.front().entryId);
    if (!word || word->reading != QStringLiteral("ネコ") || word->definition != QStringLiteral("cat")) return 19;
    try {
        auto vad = audio::makeSileroVad(app.filePath("resources/vad/ggml-silero-v6.2.0.bin").toStdWString());
        if (vad->detect(std::array<float, 512>{}).size() != 1) return 20;
    } catch (const std::exception&) { return 20; }
    if (!waitUntil(trayRegistered)) return 13;
    // Finish through the same menu command and outer event loop as a regular launch.
    QTimer::singleShot(0, desktop, [desktop]{ desktop->command(DesktopViewModel::Quit); });
    return 0;
}
}
