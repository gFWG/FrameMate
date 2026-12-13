#include "desktop/AppComposition.h"
#include "desktop/DesktopViewModel.h"
#include "desktop/OcrOverlayWindow.h"
#include "lexicon/VocabularyIndex.h"
#include "ocr/OcrEngine.h"
#include <QDir>
#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QProcess>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QScreen>
#include <QSGRendererInterface>
#include <QTemporaryDir>
#include <QTest>
#include <functional>
#include <windows.h>

using namespace myasr;

namespace {
// This is the mapping contract of the T0 game process in OcrInputTest.cpp.
struct SharedState { volatile LONG gameClicks{}, gameRightClicks{}, gameKeys{}; };

bool waitUntil(const std::function<bool()>& condition, int timeoutMs = 2000) {
    QElapsedTimer timer;
    timer.start();
    do {
        QCoreApplication::processEvents();
        if (condition()) return true;
        QTest::qWait(10);
    } while (timer.elapsed() < timeoutMs);
    return false;
}

bool click(HWND game, QPoint point, bool right = false, bool expectGame = false) {
    if (GetForegroundWindow() != game || !SetCursorPos(point.x(), point.y())) return false;
    QTest::qWait(20);
    POINT cursor{};
    if (!GetCursorPos(&cursor) || cursor.x != point.x() || cursor.y != point.y() ||
        GetForegroundWindow() != game) return false;
    const auto target = WindowFromPoint(cursor);
    DWORD process{};
    GetWindowThreadProcessId(target, &process);
    if (!target || (expectGame ? target != game : process != GetCurrentProcessId())) return false;
    INPUT events[2]{};
    events[0].type = events[1].type = INPUT_MOUSE;
    events[0].mi.dwFlags = right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
    events[1].mi.dwFlags = right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
    return SendInput(2, events, sizeof(INPUT)) == 2;
}

bool capture(const QString& name, HWND game, DWORD gameProcess) {
    const auto directory = qEnvironmentVariable("MYASR_OCR_SCREENSHOTS");
    if (directory.isEmpty()) return true;
    QTest::qWait(120);
    DWORD actualProcess{};
    GetWindowThreadProcessId(game, &actualProcess);
    RECT client{};
    POINT origin{};
    if (!IsWindow(game) || actualProcess != gameProcess || GetForegroundWindow() != game ||
        !GetClientRect(game, &client) || !ClientToScreen(game, &origin) ||
        client.right <= 0 || client.bottom <= 0 || !QDir().mkpath(directory)) return false;
    const HDC screen = GetDC(nullptr);
    if (!screen) return false;
    const HDC memory = CreateCompatibleDC(screen);
    const HBITMAP bitmap = memory ? CreateCompatibleBitmap(screen, client.right, client.bottom) : nullptr;
    if (!memory || !bitmap) {
        if (memory) DeleteDC(memory);
        ReleaseDC(nullptr, screen);
        return false;
    }
    const auto previous = SelectObject(memory, bitmap);
    const bool copied = BitBlt(memory, 0, 0, client.right, client.bottom, screen, origin.x, origin.y, SRCCOPY | CAPTUREBLT);
    SelectObject(memory, previous);
    QImage image(client.right, client.bottom, QImage::Format_RGB32);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = client.right;
    info.bmiHeader.biHeight = -client.bottom;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    const bool read = copied && !image.isNull() && GetDIBits(memory, bitmap, 0, client.bottom,
                                                              image.bits(), &info, DIB_RGB_COLORS) == client.bottom;
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return read && image.save(QDir(directory).filePath(name + ".png"));
}
}

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const auto renderer = QByteArray(argv[2]);
    if (renderer != "d3d11" && renderer != "software") return 2;
    qputenv("QSG_RHI_BACKEND", "d3d11");
    if (renderer == "software") qputenv("QT_QUICK_BACKEND", "software");
    QGuiApplication qt(argc, argv);
    const auto token = QString::number(GetCurrentProcessId());
    const auto mappingName = QStringLiteral("Local\\MyASROcrOverlay-") + token;
    const auto title = QStringLiteral("MyASR OCR overlay replay ") + token;
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                        sizeof(SharedState), mappingName.toStdWString().c_str());
    if (!mapping || GetLastError() == ERROR_ALREADY_EXISTS) return 3;
    auto* shared = static_cast<SharedState*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedState)));
    if (!shared) { CloseHandle(mapping); return 3; }
    *shared = {};
    auto cleanup = qScopeGuard([&] { UnmapViewOfFile(shared); CloseHandle(mapping); });
    QProcess game;
    game.start(QString::fromLocal8Bit(argv[1]), {"--game", mappingName, title});
    if (!game.waitForStarted(3000)) return 4;
    auto gameCleanup = qScopeGuard([&] {
        if (game.state() != QProcess::NotRunning) {
            const HWND child = FindWindowW(L"MyASROcrInputGame", title.toStdWString().c_str());
            if (child) PostMessageW(child, WM_CLOSE, 0, 0);
            if (!game.waitForFinished(2000)) { game.terminate(); game.waitForFinished(2000); }
        }
    });
    HWND gameHwnd{};
    if (!waitUntil([&] { gameHwnd = FindWindowW(L"MyASROcrInputGame", title.toStdWString().c_str()); return gameHwnd != nullptr; })) return 5;
    POINT cursor{};
    GetCursorPos(&cursor);
    auto cursorCleanup = qScopeGuard([&] { SetCursorPos(cursor.x, cursor.y); });
    SetForegroundWindow(gameHwnd);
    if (!waitUntil([&] { return GetForegroundWindow() == gameHwnd; })) {
        qWarning("SKIP: foreground activation unavailable");
        return 77;
    }
    QTemporaryDir temp;
    if (!temp.isValid()) return 6;
    const auto csv = temp.filePath("words.csv");
    QFile file(csv);
    if (!file.open(QIODevice::WriteOnly)) return 6;
    const QByteArray fixture = QByteArray("lemma_id,lemma,pronBase,definition,pos1,level\n1,猫,ネコ,\"cat\n") +
        QByteArray("A long dictionary definition for scrolling.\n").repeated(80) + "\",,N5\n";
    if (file.write(fixture) != fixture.size()) return 6;
    file.close();
    QString error;
    auto vocabulary = lexicon::VocabularyIndex::load(csv, error);
    if (!vocabulary) { qWarning().noquote() << error; return 6; }
    desktop::AppComposition app;
    app.desktop().refresh(app.snapshot());
    app.desktop().setDictionary({1}, vocabulary);
    desktop::OcrOverlayWindow overlay(app.desktop());
    int toggles = 0;
    int refreshes = 0;
    QObject::connect(&overlay, &desktop::OcrOverlayWindow::refreshRequested, &overlay, [&] { ++refreshes; });
    QObject::connect(&overlay, &desktop::OcrOverlayWindow::toggleRequested, &overlay, [&] {
        ++toggles;
        overlay.setContentVisible(!overlay.contentVisible());
    });
    POINT origin{0, 0};
    if (!ClientToScreen(gameHwnd, &origin)) return 7;
    const QRect roi(origin.x + 80, origin.y + 100, 400, 200);
    ocr::Page page;
    page.patch = QImage(roi.size(), QImage::Format_ARGB32_Premultiplied);
    page.patch.fill(Qt::transparent);
    page.rows.push_back({QRect(40, 55, 140, 34), QStringLiteral("猫です。")});
    const std::vector<core::Annotation> words{{{1}, {{0, 1, 1}}}};
    overlay.setPage(page, words, desktop::OcrUpdate::Dialogue);
    if (!overlay.present(roi) || !waitUntil([&] { return overlay.isExposed() && overlay.hasLayout(); })) return 8;
    const auto expected = renderer == "software" ? QSGRendererInterface::Software : QSGRendererInterface::Direct3D11;
    if (overlay.rendererInterface()->graphicsApi() != expected) return 9;
    if (GetForegroundWindow() != gameHwnd) return 10;
    const QPoint empty(roi.left() + 5, roi.top() + 5);
    for (int round = 0; round < 20; ++round) {
        if (!click(gameHwnd, empty) || !waitUntil([&] { return toggles == round * 2 + 1 && !overlay.contentVisible(); })) return 11;
        if (shared->gameClicks || GetForegroundWindow() != gameHwnd) return 12;
        if (round == 0) {
            QTest::qWait(100);
            const auto hidden = overlay.grabWindow();
            if (hidden.isNull()) return 13;
            for (int y = 0; y < hidden.height(); ++y)
                for (int x = 0; x < hidden.width(); ++x)
                    if (hidden.pixelColor(x, y).alpha() != 0) return 13;
            if (!capture(QString::fromLatin1(renderer) + "-original", gameHwnd, DWORD(game.processId()))) return 13;
        }
        if (!click(gameHwnd, empty) || !waitUntil([&] { return toggles == round * 2 + 2 && overlay.contentVisible(); })) return 14;
        if (shared->gameClicks || GetForegroundWindow() != gameHwnd) return 15;
    }
    const auto refreshCenter = QPointF(overlay.refreshRect().center()) * overlay.devicePixelRatio();
    const QPoint refreshPoint = roi.topLeft() + refreshCenter.toPoint();
    if (!SetCursorPos(refreshPoint.x(), refreshPoint.y()) ||
        !waitUntil([&] { return overlay.showButton(); }) ||
        !click(gameHwnd, refreshPoint) || !waitUntil([&] { return refreshes == 1; }) ||
        toggles != 40 || shared->gameClicks) return 33;
    if (!capture(QString::fromLatin1(renderer) + "-redrawn", gameHwnd, DWORD(game.processId()))) return 16;
    bool hit = false;
    QPoint hitPoint;
    for (int y = 55; y < 100 && !hit; y += 3) {
        for (int x = 35; x < 115 && !hit; x += 3) {
            SetCursorPos(roi.left() + x, roi.top() + y);
            QTest::qWait(25);
            hit = overlay.wordTip().value("surface").toString() == QStringLiteral("猫");
            if (hit) hitPoint = QPoint(roi.left() + x, roi.top() + y);
        }
    }
    if (!hit) { qWarning("OCR lookup did not open for the annotated word"); return 17; }
    if (!overlay.wordTip().value("definition").toString().startsWith(QStringLiteral("cat"))) return 18;
    auto* tip = overlay.rootObject()->findChild<QQuickWindow*>("wordTipWindow");
    if (!tip || !waitUntil([&] { return tip->isVisible(); })) return 19;
    if (!capture(QString::fromLatin1(renderer) + "-lookup", gameHwnd, DWORD(game.processId()))) return 20;
    if (!click(gameHwnd, hitPoint) || toggles != 40 || shared->gameClicks) return 28;
    auto* viewport = tip->findChild<QQuickItem*>("wordTipViewport");
    if (!viewport || !waitUntil([&] { return viewport->property("contentHeight").toDouble() > viewport->height(); })) return 30;
    RECT tipRect{};
    const auto tipHwnd = reinterpret_cast<HWND>(tip->winId());
    if (!GetWindowRect(tipHwnd, &tipRect)) return 31;
    const QPoint tipPoint((tipRect.left + tipRect.right) / 2, (tipRect.top + tipRect.bottom) / 2);
    if (!SetCursorPos(tipPoint.x(), tipPoint.y())) return 31;
    QTest::qWait(50);
    POINT tipCursor{};
    DWORD tipProcess{};
    if (!GetCursorPos(&tipCursor)) return 31;
    const auto tipTarget = WindowFromPoint(tipCursor);
    GetWindowThreadProcessId(tipTarget, &tipProcess);
    if (tipTarget != tipHwnd || tipProcess != GetCurrentProcessId() || GetForegroundWindow() != gameHwnd) return 31;
    INPUT wheel{};
    wheel.type = INPUT_MOUSE;
    wheel.mi.dwFlags = MOUSEEVENTF_WHEEL;
    wheel.mi.mouseData = DWORD(-WHEEL_DELTA);
    if (SendInput(1, &wheel, sizeof(wheel)) != 1 ||
        !waitUntil([&] { return viewport->property("contentY").toDouble() > 0; })) return 32;
    overlay.setContentVisible(false);
    if (!waitUntil([&] { return overlay.wordTip().isEmpty() && !tip->isVisible(); })) return 21;
    if (!click(gameHwnd, empty, true)) return 22;
    auto* menu = overlay.rootObject()->findChild<QQuickWindow*>("ocrMenu");
    if (!menu || !waitUntil([&] { return menu->isVisible(); })) return 23;
    if (shared->gameRightClicks || GetForegroundWindow() != gameHwnd) return 24;
    auto* toolbar = overlay.rootObject()->findChild<QQuickItem*>("ocrMenuButton");
    if (!toolbar) return 34;
    for (const bool dark : {false, true}) {
        app.desktop().previewTheme(dark ? "dark" : "light");
        const QColor surface(dark ? "#2d282d" : "#fffefd");
        const QColor hover(dark ? "#513338" : "#ffe3de");
        if (!waitUntil([&] {
                const auto button = toolbar->property("color").value<QColor>();
                return menu->color() == surface && (button == surface || button == hover);
            })) return 34;
    }
    menu->hide();
    const QPoint outside(origin.x + 15, origin.y + 65);
    if (!click(gameHwnd, outside, false, true) || !waitUntil([&] { return shared->gameClicks == 1; })) return 29;
    overlay.suspend();
    if (!waitUntil([&] { return !overlay.isVisible(); })) return 25;
    if (!click(gameHwnd, empty, false, true) || !waitUntil([&] { return shared->gameClicks == 2; })) return 26;
    INPUT key[2]{};
    key[0].type = key[1].type = INPUT_KEYBOARD;
    key[0].ki.wVk = key[1].ki.wVk = VK_SPACE;
    key[1].ki.dwFlags = KEYEVENTF_KEYUP;
    if (GetForegroundWindow() != gameHwnd || SendInput(2, key, sizeof(INPUT)) != 2 ||
        !waitUntil([&] { return shared->gameKeys >= 1; })) return 27;
    qInfo("OCR overlay %s passed toggling, lookup, menu, input release and game keyboard", renderer.constData());
    return 0;
}
