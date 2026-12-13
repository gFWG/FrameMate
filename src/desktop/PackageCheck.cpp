#include "desktop/PackageCheck.h"
#include "ocr/EngineModule.h"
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

bool nativePickerVisible(const QString& title) {
    const auto caption = title.toStdWString();
    DWORD process = 0;
    for (HWND window = nullptr; (window = FindWindowExW(nullptr, window, L"#32770", caption.c_str()));) {
        GetWindowThreadProcessId(window, &process);
        if (process == GetCurrentProcessId() && IsWindowVisible(window)) return true;
    }
    return false;
}

QQuickView* workbenchWindow() {
    for (auto* window : QGuiApplication::topLevelWindows()) {
        auto* view = qobject_cast<QQuickView*>(window);
        if (view && view->rootObject() && view->rootObject()->objectName() == "workbench")
            return view;
    }
    return nullptr;
}

bool click(QQuickItem* root, const QString& name) {
    QQuickItem* button = nullptr;
    return waitUntil([&] {
        button = root->findChild<QQuickItem*>(name);
        return button && button->isVisible() && button->isEnabled();
    }) && QMetaObject::invokeMethod(button, "click");
}

bool checkDictionaryDialog(QQuickItem* root, bool nativeFile) {
    if (!click(root, "dictionaryPage")) return false;
    QObject* dialog = nullptr;
    if (!waitUntil([&] { return (dialog = root->findChild<QObject*>("vocabularyDialog")) != nullptr; })) return false;
    if (!QMetaObject::invokeMethod(dialog, "open")) return false;
    const auto title = dialog->property("title").toString();
    // The Windows file picker is shown asynchronously on a separate thread.
    if (!waitUntil([&] { return dialog->property("visible").toBool() &&
                                (!nativeFile || nativePickerVisible(title)); })) return false;
    if (!QMetaObject::invokeMethod(dialog, "close")) return false;
    return waitUntil([&] { return !dialog->property("visible").toBool() &&
                                  (!nativeFile || !nativePickerVisible(title)); });
}
}

int checkPackage(AppRuntime& runtime, bool software) {
    // The caller supplies a fresh profile. Starting here follows the same
    // model, tray, overlay and settings paths as an ordinary first launch.
    // Exercise both the Windows pickers and Qt Quick's fallback dialog imports.
    if (software) QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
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
    if (workbenchWindow()) return 15;
    desktop->command(DesktopViewModel::Settings);
    auto* settings = workbenchWindow();
    if (!settings) return 21;
    bool settingsRendered = false;
    QObject::connect(settings, &QQuickWindow::frameSwapped, &connections,
                     [&] { settingsRendered = true; }, Qt::QueuedConnection);
    settings->update();
    if (!waitUntil([&] { return settingsRendered && settings->isExposed(); })) return 21;
    auto* root = settings->rootObject();
    if (!root->findChild<QQuickItem*>("display.historyLimit")) return 25;
    const auto* download = root->findChild<QQuickItem*>("downloadModel");
    if (!download) return 22;
    if (!download->isVisible()) return 23;
    if (!download->isEnabled()) return 24;
    const auto checkColor = [&](const QString& field) {
        if (!click(root, field)) return false;
        auto* dialog = root->findChild<QObject*>(field + "Dialog");
        return dialog && waitUntil([&] { return dialog->property("visible").toBool(); }) &&
            QMetaObject::invokeMethod(dialog, "reject") &&
            waitUntil([&] { return !dialog->property("visible").toBool(); });
    };
    if (!click(root, "colorSection") || !checkColor("display.foreground") ||
        !checkColor("display.background") || !click(root, "ocrPage") ||
        !click(root, "colorSection") || !checkColor("ocr.foreground")) return 26;
    if (!checkDictionaryDialog(root, !software)) return 27;
    const auto* network = QNetworkInformation::instance();
    if (!network || network->backendName() != QStringLiteral("networklistmanager")) return 16;
    const QDir app(QCoreApplication::applicationDirPath());
    QString error;
    const auto index = lexicon::VocabularyIndex::load(app.filePath("resources/vocabulary.csv"), error);
    if (!index || index->records() != 19066 || index->lemmas() != 19066 || index->emptyDefinitions() != 0) return 17;
    const auto cat = lexicon::Tokenizer(app.filePath("resources/unidic")).analyze("猫", *index);
    if (!cat.resourceError.isEmpty() || cat.spans.size() != 1) return 18;
    const auto* word = index->byId(cat.spans.front().entryId);
    if (!word || word->id != 28806 || word->reading != QStringLiteral("ねこ") ||
        word->pos1 != QStringLiteral("名詞") || word->level ||
        !word->definition.startsWith(QStringLiteral("· 猫"))) return 19;
    try {
        auto vad = audio::makeSileroVad(app.filePath("resources/vad/ggml-silero-v6.2.0.bin").toStdWString());
        if (vad->detect(std::array<float, 512>{}).size() != 1) return 20;
    } catch (const std::exception&) { return 20; }
    // Exercise the same isolated, absolute-path OCR module used at runtime.
    // A package check requires the optional feature, while normal ASR startup
    // must continue to work even if it cannot be loaded.
    const auto ocrModule = myasr::ocr::loadEngineModule();
    if (!ocrModule) return 28;
    using SelfTest = bool (*)() noexcept;
    const auto selfTest = reinterpret_cast<SelfTest>(GetProcAddress(ocrModule, "myasrOcrSelfTest"));
    const bool ocrOk = selfTest && selfTest();
    FreeLibrary(ocrModule);
    if (!ocrOk) return 28;
    if (!waitUntil(trayRegistered)) return 13;
    // Finish through the same menu command and outer event loop as a regular launch.
    QTimer::singleShot(0, desktop, [desktop]{ desktop->command(DesktopViewModel::Quit); });
    return 0;
}
}
