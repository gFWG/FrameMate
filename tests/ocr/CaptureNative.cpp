#include "ocr/GameCapture.h"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QProcess>
#include <QScopeGuard>
#include <QScreen>
#include <QTest>
#include <QWindow>
#include <functional>
#include <windows.h>

using myasr::ocr::GameCapture;
namespace {
LRESULT CALLBACK gameProcedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_LBUTTONDOWN: {
        const auto count = reinterpret_cast<quintptr>(GetPropW(hwnd, L"MyASRTestClicks"));
        SetPropW(hwnd, L"MyASRTestClicks", reinterpret_cast<HANDLE>(count + 1));
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(hwnd, &paint);
        RECT rect{};
        GetClientRect(hwnd, &rect);
        HBRUSH background = CreateSolidBrush(RGB(20, 150, 60));
        FillRect(dc, &rect, background);
        DeleteObject(background);
        RECT red{100, 100, 350, 250};
        HBRUSH mark = CreateSolidBrush(RGB(220, 30, 40));
        FillRect(dc, &red, mark);
        DeleteObject(mark);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    default: return DefWindowProcW(hwnd, message, wparam, lparam);
    }
}
int gameMain(const wchar_t* title) {
    // Keep the test client's physical size controllable to the pixel when
    // crossing monitors. DPI virtualization otherwise rounds in logical units.
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW type{};
    type.lpfnWndProc = gameProcedure;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"MyASROcrCaptureTestGame";
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&type)) return 1;
    HWND window = CreateWindowExW(0, type.lpszClassName, title, WS_OVERLAPPEDWINDOW,
                                  100, 100, 700, 500, nullptr, nullptr, type.hInstance, nullptr);
    if (!window) return 2;
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
bool waitUntil(const std::function<bool()>& condition, int timeoutMs = 4000) {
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
    const HWND selection = WindowFromPoint(first);
    DWORD pid{};
    GetWindowThreadProcessId(selection, &pid);
    if (!selection || pid != GetCurrentProcessId() || !SetCursorPos(first.x, first.y)) return false;
    QTest::qWait(50);
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    if (GetForegroundWindow() != game || SendInput(1, &input, sizeof(input)) != 1) return false;
    QTest::qWait(50);
    if (!SetCursorPos(last.x, last.y)) return false;
    QTest::qWait(50);
    input.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    return SendInput(1, &input, sizeof(input)) == 1;
}
bool rightClick(HWND game, POINT point) {
    DWORD pid{};
    GetWindowThreadProcessId(WindowFromPoint(point), &pid);
    if (pid != GetCurrentProcessId() || GetForegroundWindow() != game || !SetCursorPos(point.x, point.y)) return false;
    QTest::qWait(50);
    INPUT input[2]{};
    input[0].type = input[1].type = INPUT_MOUSE;
    input[0].mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
    input[1].mi.dwFlags = MOUSEEVENTF_RIGHTUP;
    return SendInput(2, input, sizeof(INPUT)) == 2;
}
bool keyEscape() {
    INPUT input[2]{};
    input[0].type = input[1].type = INPUT_KEYBOARD;
    input[0].ki.wVk = input[1].ki.wVk = VK_ESCAPE;
    input[1].ki.dwFlags = KEYEVENTF_KEYUP;
    return SendInput(2, input, sizeof(INPUT)) == 2;
}
bool click(POINT point) {
    if (!SetCursorPos(point.x, point.y)) return false;
    QTest::qWait(100);
    DWORD pid{};
    const HWND hit = WindowFromPoint(point);
    GetWindowThreadProcessId(hit, &pid);
    if (!hit || pid != GetCurrentProcessId()) {
        qWarning() << "Picker does not own click point" << hit << pid << GetCurrentProcessId();
        for (auto* window : QGuiApplication::topLevelWindows()) {
            RECT rect{};
            const auto native = reinterpret_cast<HWND>(window->winId());
            GetWindowRect(native, &rect);
            qWarning() << "Window" << native << window->isVisible() << window->geometry()
                       << rect.left << rect.top << rect.right << rect.bottom
                       << GetWindowLongPtrW(native, GWL_EXSTYLE) << GetForegroundWindow();
        }
        return false;
    }
    INPUT input[2]{};
    input[0].type = input[1].type = INPUT_MOUSE;
    input[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    input[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    return SendInput(2, input, sizeof(INPUT)) == 2;
}
}

int main(int argc, char** argv) {
    if (argc == 3 && QByteArray(argv[1]) == "--game")
        return gameMain(QString::fromLocal8Bit(argv[2]).toStdWString().c_str());
    QGuiApplication app(argc, argv);
    const auto title = QStringLiteral("MyASR Capture Test %1").arg(GetCurrentProcessId());
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(), {"--game", title});
    if (!child.waitForStarted(3000)) return 1;
    auto cleanup = qScopeGuard([&] {
        HWND hwnd = FindWindowW(L"MyASROcrCaptureTestGame", title.toStdWString().c_str());
        if (hwnd) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        if (!child.waitForFinished(2000)) { child.terminate(); child.waitForFinished(2000); }
    });
    HWND game{};
    if (!waitUntil([&] { game = FindWindowW(L"MyASROcrCaptureTestGame", title.toStdWString().c_str()); return game; })) return 2;
    SetForegroundWindow(game);
    if (!waitUntil([&] { return GetForegroundWindow() == game; })) return 77;
    POINT previousCursor{};
    GetCursorPos(&previousCursor);
    auto restore = qScopeGuard([&] { SetCursorPos(previousCursor.x, previousCursor.y); });
    POINT origin{};
    ClientToScreen(game, &origin);
    GameCapture capture;
    int initialCancels = 0;
    QObject::connect(&capture, &GameCapture::initialSelectionCancelled, &app, [&] {
        ++initialCancels;
    });
    const auto list = capture.refreshWindows();
    int index = -1;
    for (int i = 0; i < list.size(); ++i) if (list[i].contains(title)) index = i;
    if (index < 0) { qWarning("Window not enumerated"); return 3; }
    capture.setEnabled(true);
    int pickResult = -1;
    QObject::connect(&capture, &GameCapture::pickingFinished, &app, [&](bool selected) {
        pickResult = selected ? 1 : 0;
    });
    capture.startPicking();
    const auto beforeCancelledPicker = capture.calibrationRevision();
    if (!waitUntil([&] { return capture.picking(); })) {
        qWarning() << "Picker failed to open" << pickResult << capture.status();
        return 24;
    }
    if (!keyEscape()) { qWarning() << "Escape injection failed"; return 24; }
    if (!waitUntil([&] { return pickResult == 0 && !capture.picking(); })) {
        qWarning() << "Escape did not close picker" << pickResult << capture.picking()
                   << GetForegroundWindow();
        return 24;
    }
    if (capture.selected() != -1 || capture.calibrationRevision() != beforeCancelledPicker) {
        qWarning() << "Cancel chose a target or changed calibration"; return 24;
    }
    capture.startPicking();
    const POINT chosenPoint{origin.x + 110, origin.y + 110};
    if (!waitUntil([&] { return capture.picking(); }) || !click(chosenPoint)) {
        qWarning() << "Picker did not receive click" << capture.status() << capture.picking();
        return 25;
    }
    if (!waitUntil([&] { return pickResult == 1 && !capture.picking(); })) {
        qWarning() << "Picker did not select" << pickResult << capture.status() << capture.picking();
        return 25;
    }
    if (!waitUntil([&] { return GetForegroundWindow() == game; })) {
        qWarning() << "Picker did not activate game" << capture.status() << GetForegroundWindow() << game;
        return 25;
    }
    if (capture.targetTitle() != title || GetPropW(game, L"MyASRTestClicks")) {
        qWarning() << "Picker chose wrong window or click leaked" << capture.targetTitle() << title
                   << GetPropW(game, L"MyASRTestClicks");
        return 25;
    }
    if (capture.calibrationRevision() == beforeCancelledPicker) return 34;
    for (int i = 0; i < 3; ++i) {
        const auto again = capture.refreshWindows();
        if (capture.selected() < 0 || capture.selected() >= again.size() ||
            !again[capture.selected()].contains(title)) return 17;
    }
    const POINT first{origin.x + 110, origin.y + 110};
    const POINT last{origin.x + 310, origin.y + 210};
    if (!waitUntil([&] {
        DWORD pid{}; GetWindowThreadProcessId(WindowFromPoint(first), &pid);
        return pid == GetCurrentProcessId();
    })) { qWarning().noquote() << capture.status(); return 4; }
    if (!keyEscape() || !waitUntil([&] { return initialCancels == 1; }) ||
        capture.calibrated()) return 27;
    capture.calibrate();
    if (!waitUntil([&] {
        DWORD pid{}; GetWindowThreadProcessId(WindowFromPoint(first), &pid);
        return pid == GetCurrentProcessId();
    })) return 28;
    const auto beforeFirstSelection = capture.calibrationRevision();
    if (!drag(game, first, last) || !waitUntil([&] { return capture.calibrated(); }) ||
        capture.calibrationRevision() == beforeFirstSelection) return 5;
    const QRect original = capture.screenRect();
    if (std::abs(original.x() - first.x) > 1 || std::abs(original.y() - first.y) > 1 ||
        std::abs(original.width() - 201) > 2 || std::abs(original.height() - 101) > 2) {
        qWarning() << "Incorrect drag rectangle" << original;
        return 6;
    }
    QImage captured;
    int frames = 0;
    QObject::connect(&capture, &GameCapture::frame, &app, [&](QImage image) { captured = image; ++frames; });
    InvalidateRect(game, nullptr, FALSE);
    if (!waitUntil([&] { return frames > 0 || !capture.running(); }, 6000) || !capture.running() || captured.isNull()) {
        qWarning().noquote() << "Capture unavailable:" << capture.status();
        return 7;
    }
    const QColor center = captured.pixelColor(captured.width()/2, captured.height()/2);
    if (center.red() < 150 || center.green() > 100 || captured.size() != original.size()) {
        qWarning() << "Unexpected captured center" << center << captured.size() << original;
        return 8;
    }
    const auto beforeRecovery = capture.calibrationRevision();
    const int framesBeforeRecovery = frames;
    bool stoppedForRecovery = false;
    const auto observeRecovery = QObject::connect(&capture, &GameCapture::changed, &app, [&] {
        if (!capture.running()) stoppedForRecovery = true;
    });
    capture.recoverCapture();
    InvalidateRect(game, nullptr, FALSE);
    if (!stoppedForRecovery || !waitUntil([&] { return capture.running() && frames > framesBeforeRecovery; }, 6000) ||
        capture.calibrationRevision() != beforeRecovery || capture.screenRect() != original) return 36;
    QObject::disconnect(observeRecovery);
    const auto beforeCancelledSelection = capture.calibrationRevision();
    capture.calibrate();
    if (!waitUntil([&] {
        DWORD pid{}; GetWindowThreadProcessId(WindowFromPoint(first), &pid);
        return pid == GetCurrentProcessId();
    }) || !rightClick(game, first) || !waitUntil([&] { return capture.running(); }) ||
        !capture.calibrated() || capture.screenRect() != original || initialCancels != 1 ||
        capture.calibrationRevision() != beforeCancelledSelection) return 9;
    capture.calibrate();
    if (!waitUntil([&] {
        DWORD pid{}; GetWindowThreadProcessId(WindowFromPoint(first), &pid);
        return pid == GetCurrentProcessId();
    }) || !keyEscape() || !waitUntil([&] { return capture.running(); }) ||
        !capture.calibrated() || capture.screenRect() != original || initialCancels != 1 ||
        capture.calibrationRevision() != beforeCancelledSelection) return 26;
    // Selecting the same rectangle again still establishes a new baseline.
    capture.calibrate();
    if (!waitUntil([&] {
        DWORD pid{}; GetWindowThreadProcessId(WindowFromPoint(first), &pid);
        return pid == GetCurrentProcessId();
    }) || !drag(game, first, last) || !waitUntil([&] {
        return capture.calibrationRevision() > beforeCancelledSelection && capture.running();
    }) || capture.screenRect() != original) return 35;
    const auto beforeMove = capture.calibrationRevision();
    RECT before{};
    GetWindowRect(game, &before);
    int stopsDuringMove = 0;
    const auto observeMove = QObject::connect(&capture, &GameCapture::changed, &app, [&] {
        if (!capture.running()) ++stopsDuringMove;
    });
    const int framesBeforeMove = frames;
    SetWindowPos(game, nullptr, before.left + 50, before.top + 30, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
    if (!waitUntil([&] { return capture.screenRect().topLeft() == original.topLeft() + QPoint(50, 30); })) return 10;
    InvalidateRect(game, nullptr, FALSE);
    if (!waitUntil([&] { return frames > framesBeforeMove; }) || stopsDuringMove != 0 ||
        captured.pixelColor(captured.width()/2, captured.height()/2).red() < 150 ||
        capture.calibrationRevision() != beforeMove) return 18;
    QObject::disconnect(observeMove);
    RECT clientBounds{};
    GetClientRect(game, &clientBounds);
    const int oldWidth = clientBounds.right - clientBounds.left;
    const int oldHeight = clientBounds.bottom - clientBounds.top;
    const int nextWidth = qRound(oldWidth * 0.9);
    const int nextHeight = qRound(oldHeight * 0.9);
    GetWindowRect(game, &before);
    const QRect priorScale = capture.screenRect();
    SetWindowPos(game, nullptr, 0, 0, before.right-before.left + nextWidth-oldWidth,
                 before.bottom-before.top + nextHeight-oldHeight, SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
    GetClientRect(game, &clientBounds);
    qInfo("resize from %dx%d to %ldx%ld (requested %dx%d)", oldWidth, oldHeight,
          clientBounds.right-clientBounds.left, clientBounds.bottom-clientBounds.top, nextWidth, nextHeight);
    if (!waitUntil([&] { return capture.running() && capture.screenRect().size() != priorScale.size(); }) ||
        !capture.calibrated() || capture.calibrationRevision() == beforeMove ||
        std::abs(capture.screenRect().width() - priorScale.width()*0.9) > 3 ||
        std::abs(capture.screenRect().height() - priorScale.height()*0.9) > 3) {
        qWarning() << "Equal-ratio resize failed:" << capture.status().toUtf8().toHex()
                   << "previous" << priorScale << "current" << capture.screenRect()
                   << "client" << oldWidth << oldHeight << "requested" << nextWidth << nextHeight
                   << "running" << capture.running() << "calibrated" << capture.calibrated();
        return 23;
    }
    const auto beforePause = capture.calibrationRevision();
    capture.setEnabled(false);
    if (capture.running() || !capture.calibrated() || capture.selected() < 0) return 11;
    capture.refreshWindows();
    if (capture.selected() < 0) return 19;
    capture.setEnabled(true);
    if (!waitUntil([&] { return capture.running(); }) || capture.calibrationRevision() != beforePause) return 12;
    QWindow other;
    other.resize(100, 100);
    other.show();
    const HWND otherHwnd = reinterpret_cast<HWND>(other.winId());
    SetForegroundWindow(otherHwnd);
    if (!waitUntil([&] { return GetForegroundWindow() == otherHwnd; })) return 77;
    if (!waitUntil([&] { return !capture.running(); }) || !capture.calibrated()) return 20;
    other.hide();
    SetForegroundWindow(game);
    if (!waitUntil([&] { return capture.running(); })) return 21;
    ShowWindow(game, SW_MINIMIZE);
    if (!waitUntil([&] { return !capture.running(); }) || !capture.calibrated() || capture.selected() < 0) return 13;
    ShowWindow(game, SW_RESTORE);
    SetForegroundWindow(game);
    if (!waitUntil([&] { return capture.running(); })) return 14;
    const QRect beforeTransition = capture.screenRect();
    GetWindowRect(game, &before);
    SetWindowPos(game, nullptr, 0, 0, before.right-before.left+100, before.bottom-before.top,
                 SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
    if (!waitUntil([&] { return !capture.calibrated() && !capture.running(); })) return 15;
    if (!waitUntil([&] { return capture.status().contains(QStringLiteral("重新框选")); }) ||
        !capture.screenRect().isEmpty() || capture.running()) return 28;
    // Hold the intermediate aspect ratio over multiple polls, then restore it.
    // The old selection must still be available, with no rounding drift.
    const int previousFrames = frames;
    SetWindowPos(game, nullptr, 0, 0, before.right-before.left, before.bottom-before.top,
                 SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
    if (!waitUntil([&] {
            return capture.running() && capture.calibrated() && capture.screenRect() == beforeTransition &&
                   frames > previousFrames && captured.size() == beforeTransition.size();
        })) return 29;

    // Exercise the picker-to-selector handoff on a maximized secondary display.
    // A delayed Qt DPI change used to shrink the selector after it was shown.
    for (auto* screen : app.screens()) {
        if (screen == app.primaryScreen()) continue;
        const QPoint pos = screen->geometry().topLeft() + QPoint(40, 40);
        const auto beforeDpiChange = capture.calibrationRevision();
        RECT oldClient{};
        GetClientRect(game, &oldClient);
        SetWindowPos(game, nullptr, pos.x(), pos.y(), 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
        if (screen->devicePixelRatio() != app.primaryScreen()->devicePixelRatio()) {
            // Preserve physical client dimensions to isolate the DPI change.
            RECT moved{}, newClient{};
            GetWindowRect(game, &moved);
            GetClientRect(game, &newClient);
            SetWindowPos(game, nullptr, 0, 0, moved.right - moved.left + oldClient.right - newClient.right,
                         moved.bottom - moved.top + oldClient.bottom - newClient.bottom,
                         SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
            if (!waitUntil([&] {
                    return capture.running() && capture.calibrationRevision() > beforeDpiChange &&
                           capture.screenRect().size() == beforeTransition.size();
                })) {
                qWarning() << "Cross-monitor calibration failed" << capture.status() << beforeTransition
                           << capture.screenRect() << beforeDpiChange << capture.calibrationRevision();
                return 36;
            }
            qInfo() << "Same-size DPI reset" << app.primaryScreen()->devicePixelRatio()
                    << screen->devicePixelRatio() << capture.screenRect();
        }
        capture.clear();
        ShowWindow(game, SW_MAXIMIZE);
        if (!waitUntil([&] { return IsZoomed(game) && GetForegroundWindow() == game; })) return 30;
        RECT client{};
        GetClientRect(game, &client);
        POINT topLeft{8, 8}, bottomRight{client.right - 9, client.bottom - 9};
        ClientToScreen(game, &topLeft);
        ClientToScreen(game, &bottomRight);
        pickResult = -1;
        capture.startPicking();
        if (!click(topLeft) || !waitUntil([&] { return pickResult == 1 && !capture.picking(); }) ||
            capture.targetTitle() != title) return 31;
        QTest::qWait(300);
        const HWND selector = WindowFromPoint(topLeft);
        DWORD pid{};
        GetWindowThreadProcessId(selector, &pid);
        if (pid != GetCurrentProcessId() || WindowFromPoint(bottomRight) != selector) {
            qWarning() << "Incomplete maximized selector on" << screen->name() << screen->devicePixelRatio();
            return 32;
        }
        if (!rightClick(game, bottomRight) || !waitUntil([&] { return initialCancels == 2; })) return 33;
        break;
    }
    PostMessageW(game, WM_CLOSE, 0, 0);
    if (!waitUntil([&] { return capture.selected() < 0 && !capture.running(); })) return 16;
    capture.setEnabled(false);
    capture.clear();
    if (capture.selected() != -1 || capture.running() || capture.calibrated() || !capture.screenRect().isEmpty()) return 22;
    qInfo("capture PASS frame=%dx%d center=(%d,%d,%d), refresh, selection cancel, move without restart, proportional resize, focus, pause, minimize, resize, close",
          captured.width(), captured.height(), center.red(), center.green(), center.blue());
    return 0;
}
