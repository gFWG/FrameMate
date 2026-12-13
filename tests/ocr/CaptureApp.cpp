#include "desktop/AppRuntime.h"
#include "desktop/OcrController.h"
#include "desktop/OcrOverlayWindow.h"
#include "resources/SettingsCodec.h"
#include "net/WinHttpTransport.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QQuickItem>
#include <QQuickView>
#include <QScopeGuard>
#include <QSGRendererInterface>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>
#include <functional>
#include <optional>
#include <windows.h>

namespace {
QImage fixture, otherPage;
LRESULT CALLBACK gameProcedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_APP+1:
        fixture.swap(otherPage);
        InvalidateRect(hwnd,nullptr,FALSE);
        UpdateWindow(hwnd);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const HDC dc = BeginPaint(hwnd, &paint);
        RECT client{};
        GetClientRect(hwnd, &client);
        const HBRUSH background = CreateSolidBrush(RGB(25, 29, 35));
        FillRect(dc, &client, background);
        DeleteObject(background);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = fixture.width();
        info.bmiHeader.biHeight = -fixture.height();
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        StretchDIBits(dc, 10, 10, fixture.width(), fixture.height(), 0, 0,
                      fixture.width(), fixture.height(), fixture.constBits(), &info, DIB_RGB_COLORS, SRCCOPY);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    default: return DefWindowProcW(hwnd, message, wparam, lparam);
    }
}
int gameMain(const wchar_t* title, const QString& path) {
    const QImage source(path);
    if (source.size() != QSize(1660, 964)) return 1;
    fixture = source.copy(QRect(92, 743, 1260, 172)).convertToFormat(QImage::Format_RGB32);
    otherPage = QImage(QFileInfo(path).dir().filePath("5.png")).copy(QRect(92,743,1260,172))
                    .convertToFormat(QImage::Format_RGB32);
    WNDCLASSW type{};
    type.lpfnWndProc = gameProcedure;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"MyASROcrCaptureAppGame";
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&type)) return 2;
    RECT bounds{0, 0, fixture.width() + 20, fixture.height() + 20};
    AdjustWindowRectEx(&bounds, WS_OVERLAPPEDWINDOW, FALSE, 0);
    HWND window = CreateWindowExW(0, type.lpszClassName, title, WS_OVERLAPPEDWINDOW,
                                  30, 30, bounds.right - bounds.left, bounds.bottom - bounds.top,
                                  nullptr, nullptr, type.hInstance, nullptr);
    if (!window) return 3;
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
bool waitUntil(const std::function<bool()>& condition, int timeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    do {
        QCoreApplication::processEvents();
        if (condition()) return true;
        QTest::qWait(10);
    } while (timer.elapsed() < timeoutMs);
    return false;
}
bool drag(HWND game, POINT first, POINT last) {
    if (GetForegroundWindow() != game) return false;
    DWORD pid{};
    GetWindowThreadProcessId(WindowFromPoint(first), &pid);
    if (pid != GetCurrentProcessId() || !SetCursorPos(first.x, first.y)) return false;
    QTest::qWait(50);
    INPUT event{};
    event.type = INPUT_MOUSE;
    event.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    if (SendInput(1, &event, sizeof(event)) != 1) return false;
    QTest::qWait(50);
    if (!SetCursorPos(last.x, last.y)) return false;
    QTest::qWait(50);
    event.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    return SendInput(1, &event, sizeof(event)) == 1;
}
myasr::desktop::OcrOverlayWindow* currentOverlay() {
    for (auto* window : QGuiApplication::topLevelWindows()) {
        auto* overlay = qobject_cast<myasr::desktop::OcrOverlayWindow*>(window);
        if (overlay && overlay->objectName() == QStringLiteral("ocrOverlay")) return overlay;
    }
    return nullptr;
}
}

int main(int argc, char** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc >= 3 && QByteArray(argv[1]) == "--renderer") {
        qputenv("QSG_RHI_BACKEND", "d3d11");
        if (QByteArray(argv[2]) == "software") qputenv("QT_QUICK_BACKEND", "software");
    }
    QGuiApplication app(argc, argv);
    if (argc == 4 && QByteArray(argv[1]) == "--game")
        return gameMain(QString::fromLocal8Bit(argv[2]).toStdWString().c_str(), QString::fromLocal8Bit(argv[3]));
    const QString imagePath = QString::fromUtf8(MYASR_OCR_APP_TEST_IMAGE);
    if (QImage(imagePath).size() != QSize(1660, 964) ||
        QImage(QFileInfo(imagePath).dir().filePath("5.png")).size()!=QSize(1660,964)) {
        qWarning("SKIP: optional test screenshots 5.png and 6.png are unavailable");
        return 77;
    }
    QTemporaryDir profile;
    if (!profile.isValid()) return 4;
    auto settings = myasr::resources::codec::defaults();
    myasr::resources::codec::assign(settings, "display.mode", "ocr");
    QFile settingsFile(profile.filePath("settings.json"));
    const auto settingsBytes = QJsonDocument(settings).toJson();
    if (!settingsFile.open(QIODevice::WriteOnly) || settingsFile.write(settingsBytes) != settingsBytes.size()) return 5;
    settingsFile.close();
    myasr::desktop::RuntimeOptions options;
    options.desktop = [] { return std::optional<bool>(true); };
    myasr::desktop::AppRuntime runtime(profile.path(), true, myasr::net::makeWinHttpTransport(), std::move(options));
    if (!runtime.start()) return 6;
    auto& composition = runtime.app();
    auto& ocr = composition.ocr();
    if (!waitUntil([&] { return runtime.settings().ready() && composition.snapshot().loaded && ocr.ocrMode(); }, 12000)) {
        qWarning().noquote() << "OCR startup failed" << runtime.settings().message() << ocr.status();
        return 7;
    }
    if (composition.snapshot().visible || composition.snapshot().outstandingOwners != 0) return 8;
    QPointer<QQuickItem> start;
    if (!waitUntil([&] {
        for (auto* window : QGuiApplication::topLevelWindows()) {
            auto* view = qobject_cast<QQuickView*>(window);
            if (!view || !view->isExposed() || !view->rootObject() ||
                view->rootObject()->objectName() != "workbench") continue;
            start = view->rootObject()->findChild<QQuickItem*>("startOcr");
            return start && start->isVisible() && start->isEnabled();
        }
        return false;
    })) return 11;
    const auto title = QStringLiteral("MyASR OCR full pipeline %1").arg(GetCurrentProcessId());
    QProcess game;
    game.start(QCoreApplication::applicationFilePath(), {"--game", title, imagePath});
    if (!game.waitForStarted(3000)) return 9;
    auto cleanup = qScopeGuard([&] {
        const HWND child = FindWindowW(L"MyASROcrCaptureAppGame", title.toStdWString().c_str());
        if (child) PostMessageW(child, WM_CLOSE, 0, 0);
        if (!game.waitForFinished(2000)) { game.terminate(); game.waitForFinished(2000); }
    });
    HWND gameHwnd{};
    if (!waitUntil([&] { gameHwnd = FindWindowW(L"MyASROcrCaptureAppGame", title.toStdWString().c_str()); return gameHwnd; })) return 10;
    SetForegroundWindow(gameHwnd);
    if (!waitUntil([&] { return GetForegroundWindow() == gameHwnd; })) return 77;
    POINT origin{}, previousCursor{};
    ClientToScreen(gameHwnd, &origin);
    GetCursorPos(&previousCursor);
    auto restore = qScopeGuard([&] { SetCursorPos(previousCursor.x, previousCursor.y); });
    const POINT first{origin.x + 10, origin.y + 10};
    const POINT last{origin.x + 1269, origin.y + 181};
    if (!start || !QMetaObject::invokeMethod(start.data(), "click") ||
        !waitUntil([&] { return ocr.picking(); })) return 11;
    const POINT target{origin.x + 300, origin.y + 100};
    if (!SetCursorPos(target.x, target.y)) return 29;
    QTest::qWait(150);
    DWORD pid{};
    GetWindowThreadProcessId(WindowFromPoint(target), &pid);
    if (pid != GetCurrentProcessId()) return 30;
    INPUT click[2]{};
    click[0].type = click[1].type = INPUT_MOUSE;
    click[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    click[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    if (SendInput(2, click, sizeof(INPUT)) != 2 || !waitUntil([&] {
        return !ocr.picking() && ocr.targetTitle().contains(title) && GetForegroundWindow() == gameHwnd;
    })) return 31;
    if (!waitUntil([&] {
        DWORD pid{}; GetWindowThreadProcessId(WindowFromPoint(first), &pid);
        return pid == GetCurrentProcessId();
    })) {
        qWarning().noquote() << "Calibration window unavailable" << ocr.status();
        return 12;
    }
    if (!drag(gameHwnd, first, last) || !waitUntil([&] { return ocr.calibrated(); })) return 13;
    InvalidateRect(gameHwnd, nullptr, FALSE);
    if (!waitUntil([&] {
        const auto* overlay = currentOverlay();
        return overlay && overlay->isVisible() && overlay->hasLayout();
    }, 20000)) {
        qWarning().noquote() << "No recognized overlay" << ocr.status();
        return 14;
    }
    auto* overlay = currentOverlay();
    QTest::qWait(150);
    RECT actual{};
    if (!GetWindowRect(reinterpret_cast<HWND>(overlay->winId()),&actual) ||
        actual.left!=first.x || actual.top!=first.y || actual.right!=last.x+1 || actual.bottom!=last.y+1) {
        qWarning("Expected [%ld,%ld,%ld,%ld), got [%ld,%ld,%ld,%ld)",
                 first.x,first.y,last.x+1,last.y+1,actual.left,actual.top,actual.right,actual.bottom);
        return 22;
    }
    const auto expectedRenderer = argc >= 3 && QByteArray(argv[2]) == "software" ?
        QSGRendererInterface::Software : QSGRendererInterface::Direct3D11;
    if (overlay->rendererInterface()->graphicsApi() != expectedRenderer) {qWarning("renderer mismatch"); return 21;}
    // The target stays static. A manual refresh must still run recognition and rebuild the layout.
    const auto center = QPointF(overlay->refreshRect().center()) * overlay->devicePixelRatio();
    const POINT refreshPoint{first.x + qRound(center.x()), first.y + qRound(center.y())};
    if (!SetCursorPos(refreshPoint.x, refreshPoint.y) ||
        !waitUntil([&] { return overlay->showButton() && overlay->hoveredButton() == overlay->refreshRect(); })) {
        qWarning() << "Refresh target unavailable" << overlay->refreshRect() << overlay->hoveredButton();
        return 32;
    }
    QSignalSpy refresh(overlay, &myasr::desktop::OcrOverlayWindow::refreshRequested);
    GetWindowThreadProcessId(WindowFromPoint(refreshPoint), &pid);
    if (pid != GetCurrentProcessId() || GetForegroundWindow() != gameHwnd ||
        SendInput(2, click, sizeof(INPUT)) != 2 || !waitUntil([&] { return refresh.size() == 1; })) {
        qWarning("Refresh click did not reach the overlay");
        return 33;
    }
    if (!waitUntil([&] { return overlay->hasLayout(); }, 10000) ||
        !overlay->contentVisible() || GetForegroundWindow() != gameHwnd) {
        qWarning().noquote() << "No layout after manual refresh" << ocr.status();
        return 34;
    }
    // Find an actual dictionary word without hardcoding the tokenizer's choice.
    int probe=0;
    if (!waitUntil([&] {
        if (!overlay->wordTip().isEmpty()) return true;
        if (GetForegroundWindow()==gameHwnd) SetCursorPos(first.x+30+20*(probe++%54),first.y+30);
        return false;
    },12000)) {
        qWarning("No lookup from the packaged vocabulary on recognized text");
        return 23;
    }
    SetCursorPos(origin.x+3,origin.y+3);
    if (!waitUntil([&] {return !overlay->showButton() && overlay->wordTip().isEmpty();})) return 24;
    // Measure startup and word-tip transitions separately from steady state.
    QSignalSpy transitionFrames(overlay,&QQuickWindow::frameSwapped);
    QTest::qWait(1000);
    qInfo() << "transition frames" << transitionFrames.size();
    QSignalSpy idleFrames(overlay,&QQuickWindow::frameSwapped);
    QTest::qWait(1500);
    qInfo() << "idle frames" << idleFrames.size();
    if (idleFrames.size()>10) {
        qWarning("Unexpected continuous redraw of a static overlay");
        return 28;
    }
    if (!overlay->isVisible() || !overlay->hasLayout() || GetForegroundWindow() != gameHwnd) return 17;
    const auto output = overlay->grabWindow();
    if (output.isNull() || !output.hasAlphaChannel()) return 15;
    int visible = 0;
    for (int y = 0; y < output.height(); ++y)
        for (int x = 0; x < output.width(); ++x)
            visible += output.pixelColor(x, y).alpha() != 0;
    if (visible < 100) return 16;
    const auto outputDir = qEnvironmentVariable("MYASR_OCR_APP_EVIDENCE");
    if (!outputDir.isEmpty()) {
        const QDir evidence(outputDir + (expectedRenderer==QSGRendererInterface::Software ? "/software" : "/d3d11"));
        if (!QDir().mkpath(evidence.path()) || !output.save(evidence.filePath("overlay.png"))) return 18;
        auto base = QImage(imagePath).copy(QRect(92, 743, 1260, 172)).convertToFormat(QImage::Format_RGB32);
        QPainter painter(&base);
        painter.drawImage(base.rect(), output);
        painter.end();
        if (!base.save(evidence.filePath("composite.png"))) return 19;
    }
    const double locked = overlay->fontSizePx();
    for (int turn=0; turn<6; ++turn) {
        QElapsedTimer timer;
        timer.start();
        PostMessageW(gameHwnd,WM_APP+1,0,0);
        if (!waitUntil([&]{return !overlay->hasLayout();})) return 25;
        const auto removed=timer.elapsed();
        QSignalSpy swaps(overlay,&QQuickWindow::frameSwapped);
        if (!waitUntil([&]{return overlay->hasLayout();},10000)) return 26;
        if (overlay->fontSizePx() != locked) {
            qWarning() << "Font changed between two and three rows" << locked << overlay->fontSizePx();
            return 35;
        }
        const int before=swaps.size();
        overlay->update();
        if (!waitUntil([&] {return swaps.size()>before;},2000)) return 27;
        qInfo("turn=%d old_removed_ms=%lld displayed_ms=%lld",turn+1,removed,timer.elapsed());
        QTest::qWait(120);
    }
    qInfo("capture-app PASS real WGC, Small OCR, repair and layout; %dx%d visible_pixels=%d",
          output.width(), output.height(), visible);
    composition.dispatch(myasr::core::Exit{});
    if (!waitUntil([&] { return composition.finished(); }, 10000)) return 20;
    return 0;
}
