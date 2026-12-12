#include <QElapsedTimer>
#include <QGuiApplication>
#include <QProcess>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickView>
#include <QScreen>
#include <QSGRendererInterface>
#include <QScopeGuard>
#include <QTest>
#include <QTimer>
#include <functional>
#include <memory>
#include <windows.h>
#pragma comment(lib, "Msimg32.lib")

namespace {
struct SharedState {
    volatile LONG gameClicks{};
    volatile LONG gameRightClicks{};
    volatile LONG gameKeys{};
};
SharedState* gameState{};

LRESULT CALLBACK gameProcedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_LBUTTONDOWN: InterlockedIncrement(&gameState->gameClicks); return 0;
    case WM_RBUTTONDOWN: InterlockedIncrement(&gameState->gameRightClicks); return 0;
    case WM_KEYDOWN:
        if (wparam == VK_SPACE) {
            InterlockedIncrement(&gameState->gameKeys);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(hwnd, &paint);
        RECT client{};
        GetClientRect(hwnd, &client);
        const HBRUSH scene = CreateSolidBrush(RGB(89, 119, 142));
        FillRect(dc, &client, scene);
        DeleteObject(scene);
        const HBRUSH figure = CreateSolidBrush(RGB(176, 122, 94));
        const HGDIOBJ originalBrush = SelectObject(dc, figure);
        Ellipse(dc, client.right / 2 - 80, 40, client.right / 2 + 80, client.bottom);
        SelectObject(dc, originalBrush);
        DeleteObject(figure);
        const RECT dialogue{20, client.bottom - 150, client.right - 20, client.bottom - 30};
        const int boxWidth = dialogue.right - dialogue.left, boxHeight = dialogue.bottom - dialogue.top;
        const HDC boxDc = CreateCompatibleDC(dc);
        const HBITMAP boxBitmap = CreateCompatibleBitmap(dc, boxWidth, boxHeight);
        const HGDIOBJ originalBitmap = SelectObject(boxDc, boxBitmap);
        const HBRUSH box = CreateSolidBrush(RGB(15, 20, 31));
        const RECT boxRect{0, 0, boxWidth, boxHeight};
        FillRect(boxDc, &boxRect, box);
        const BLENDFUNCTION blend{AC_SRC_OVER, 0, 155, 0};
        AlphaBlend(dc, dialogue.left, dialogue.top, boxWidth, boxHeight, boxDc, 0, 0, boxWidth, boxHeight, blend);
        DeleteObject(box);
        SelectObject(boxDc, originalBitmap);
        DeleteObject(boxBitmap);
        DeleteDC(boxDc);
        const HBRUSH mark = CreateSolidBrush(RGB(255, 0, 255));
        const RECT marks[]{{0, 0, 8, 8}, {client.right - 8, 0, client.right, 8},
                           {0, client.bottom - 8, 8, client.bottom},
                           {client.right - 8, client.bottom - 8, client.right, client.bottom}};
        for (const auto& corner : marks) FillRect(dc, &corner, mark);
        DeleteObject(mark);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        const wchar_t* text = gameState->gameKeys % 2 ?
            L"\x6b21\x306e\x6587\x7ae0\x3092\x8868\x793a\x3057\x307e\x3059\x3002" :
            L"\x3053\x3093\x306b\x3061\x306f\x3001\x30c6\x30b9\x30c8\x3067\x3059\x3002";
        TextOutW(dc, dialogue.left + 15, dialogue.top + 20, text, static_cast<int>(wcslen(text)));
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    default: return DefWindowProcW(hwnd, message, wparam, lparam);
    }
}

int gameMain(const wchar_t* mappingName, const wchar_t* title) {
    HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, mappingName);
    if (!mapping) return 1;
    gameState = static_cast<SharedState*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedState)));
    if (!gameState) { CloseHandle(mapping); return 2; }
    WNDCLASSW type{};
    type.lpfnWndProc = gameProcedure;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"MyASROcrInputGame";
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&type)) return 3;
    HWND window = CreateWindowExW(0, type.lpszClassName, title, WS_OVERLAPPEDWINDOW,
                                  80, 80, 650, 480, nullptr, nullptr, type.hInstance, nullptr);
    if (!window) return 4;
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    UnmapViewOfFile(gameState);
    CloseHandle(mapping);
    return 0;
}

class Probe : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool showing READ showing NOTIFY changed)
public:
    bool showing() const { return showing_; }
    Q_INVOKABLE void leftClick() { showing_ = !showing_; ++left; emit changed(); }
    Q_INVOKABLE void rightClick() { ++right; }
    Q_INVOKABLE void hovered() { ++hover; }
    Q_INVOKABLE void wheeled() { ++wheel; }
    int left{}, right{}, hover{}, wheel{};
signals:
    void changed();
private:
    bool showing_{true};
};

class Overlay : public QQuickView {
public:
    bool nativeEvent(const QByteArray& type, void* message, qintptr* result) override {
        auto* event = static_cast<MSG*>(message);
        if (event->message == WM_MOUSEACTIVATE) { *result = MA_NOACTIVATE; return true; }
        if (event->message == WM_APP + 31) {
            if (rootObject()) QMetaObject::invokeMethod(rootObject(), "openMenu");
            *result = 0;
            return true;
        }
        return QQuickView::nativeEvent(type, message, result);
    }
};

class InputSurface {
public:
    InputSurface(Probe& probe, HWND overlay) : probe_(probe), overlay_(overlay) {
        WNDCLASSW type{};
        type.lpfnWndProc = &InputSurface::procedure;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"MyASROcrInputSurface";
        type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&type);
        RECT bounds{};
        GetWindowRect(overlay, &bounds);
        hwnd_ = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                type.lpszClassName, L"", WS_POPUP,
                                bounds.left, bounds.top, bounds.right - bounds.left,
                                bounds.bottom - bounds.top, nullptr, nullptr, type.hInstance, this);
        if (hwnd_) SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    ~InputSurface() { if (hwnd_) DestroyWindow(hwnd_); }
    HWND hwnd() const { return hwnd_; }
private:
    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
        auto* self = reinterpret_cast<InputSurface*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<InputSurface*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, wparam, lparam);
        switch (message) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_LBUTTONUP: self->probe_.leftClick(); return 0;
        case WM_RBUTTONUP:
            self->probe_.rightClick();
            SendMessageW(self->overlay_, WM_APP + 31, 0, 0);
            return 0;
        case WM_MOUSEMOVE: self->probe_.hovered(); return 0;
        case WM_MOUSEWHEEL: self->probe_.wheeled(); return 0;
        default: return DefWindowProcW(hwnd, message, wparam, lparam);
        }
    }
    Probe& probe_;
    HWND overlay_{};
    HWND hwnd_{};
};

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

bool injectMouse(HWND game, QPoint screenPoint, DWORD action, HWND expected) {
    if (GetForegroundWindow() != game) return false;
    POINT point{screenPoint.x(), screenPoint.y()};
    HWND target = WindowFromPoint(point);
    if (target != expected) {
        qWarning("Unexpected target at (%ld,%ld), got %p expected %p", point.x, point.y,
                 static_cast<void*>(target), static_cast<void*>(expected));
        return false;
    }
    if (!SetCursorPos(point.x, point.y)) return false;
    QTest::qWait(15);
    POINT actual{};
    if (!GetCursorPos(&actual) || actual.x != point.x || actual.y != point.y ||
        GetForegroundWindow() != game || WindowFromPoint(actual) != expected) return false;
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = action;
    return SendInput(1, &input, sizeof(input)) == 1;
}

bool click(HWND game, QPoint point, HWND expected, bool right = false) {
    if (!injectMouse(game, point, right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN, expected)) return false;
    return injectMouse(game, point, right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP, expected);
}
}

int main(int argc, char** argv) {
    if (argc == 4 && QByteArray(argv[1]) == "--game")
        return gameMain(QString::fromLocal8Bit(argv[2]).toStdWString().c_str(),
                        QString::fromLocal8Bit(argv[3]).toStdWString().c_str());
    const QByteArray renderer = argc >= 3 ? QByteArray(argv[2]) : QByteArray("d3d11");
    if (renderer != "d3d11" && renderer != "software") return 2;
    qputenv("QSG_RHI_BACKEND", "d3d11");
    if (renderer == "software") qputenv("QT_QUICK_BACKEND", "software");
    QGuiApplication app(argc, argv);
    const auto token = QString::number(GetCurrentProcessId());
    const auto mappingName = QStringLiteral("Local\\MyASROcrInput-") + token;
    const auto title = QStringLiteral("MyASR OCR input test ") + token;
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                        sizeof(SharedState), mappingName.toStdWString().c_str());
    if (!mapping || GetLastError() == ERROR_ALREADY_EXISTS) return 3;
    auto* shared = static_cast<SharedState*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedState)));
    if (!shared) { CloseHandle(mapping); return 3; }
    *shared = {};
    auto cleanup = qScopeGuard([&] { UnmapViewOfFile(shared); CloseHandle(mapping); });
    QProcess game;
    game.start(QCoreApplication::applicationFilePath(), {"--game", mappingName, title});
    if (!game.waitForStarted(3000)) return 4;
    auto gameCleanup = qScopeGuard([&] {
        if (game.state() != QProcess::NotRunning) {
            const HWND child = FindWindowW(L"MyASROcrInputGame", title.toStdWString().c_str());
            if (child) PostMessageW(child, WM_CLOSE, 0, 0);
            if (!game.waitForFinished(2000)) { game.terminate(); game.waitForFinished(2000); }
        }
    });
    HWND gameHwnd{};
    if (!waitUntil([&] { gameHwnd = FindWindowW(L"MyASROcrInputGame", title.toStdWString().c_str()); return gameHwnd; })) return 5;
    POINT originalCursor{};
    GetCursorPos(&originalCursor);
    auto cursorCleanup = qScopeGuard([&] { SetCursorPos(originalCursor.x, originalCursor.y); });
    SetForegroundWindow(gameHwnd);
    if (!waitUntil([&] { return GetForegroundWindow() == gameHwnd; })) {
        qWarning("SKIP: foreground activation unavailable");
        return 77;
    }
    POINT origin{0, 0};
    ClientToScreen(gameHwnd, &origin);
    const int width = 400, height = 200;
    Probe probe;
    Overlay overlay;
    overlay.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
    overlay.setColor(Qt::transparent);
    overlay.setResizeMode(QQuickView::SizeRootObjectToView);
    overlay.setGeometry(origin.x + 80, origin.y + 100, width, height);
    overlay.rootContext()->setContextProperty("probe", &probe);
    QQmlComponent component(overlay.engine());
    const QByteArray qml = R"QML(
import QtQuick
import QtQuick.Controls
Item {
    property alias menuVisible: menu.visible
    property alias textVisible: textArea.visible
    function openMenu() { menu.open() }
    function closeMenu() { menu.close() }
    Text { id: textArea; anchors.centerIn: parent; text: "OCR \u65e5\u672c\u8a9e"; color: "white"; visible: probe.showing }
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        hoverEnabled: true
        onPositionChanged: probe.hovered()
        onWheel: (wheel) => { probe.wheeled(); wheel.accepted = true }
        onClicked: (mouse) => { if (mouse.button === Qt.LeftButton) probe.leftClick(); else { probe.rightClick(); menu.open() } }
    }
    Menu { id: menu; MenuItem { text: "Test" } }
}
)QML";
    component.setData(qml, QUrl());
    QObject* root = component.create();
    if (!root) { qWarning().noquote() << component.errorString(); return 6; }
    overlay.setContent(QUrl(), &component, root);
    overlay.show();
    if (!waitUntil([&] { return overlay.isExposed(); })) return 77;
    const auto api = overlay.rendererInterface()->graphicsApi();
    const auto expectedApi = renderer == "software" ? QSGRendererInterface::Software : QSGRendererInterface::Direct3D11;
    if (api != expectedApi) {
        qWarning("Requested renderer %s was not selected, graphics API=%d", renderer.constData(), static_cast<int>(api));
        return 7;
    }
    HWND overlayHwnd = reinterpret_cast<HWND>(overlay.winId());
    SetWindowLongPtrW(overlayHwnd, GWL_EXSTYLE, GetWindowLongPtrW(overlayHwnd, GWL_EXSTYLE) | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW);
    SetWindowPos(overlayHwnd, HWND_TOPMOST, origin.x + 80, origin.y + 100, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    QTest::qWait(300);
    const QImage visible = overlay.grabWindow();
    bool containsText = false;
    for (int y = 0; y < visible.height() && !containsText; ++y)
        for (int x = 0; x < visible.width(); ++x)
            if (visible.pixelColor(x, y).alpha() != 0) { containsText = true; break; }
    if (visible.isNull() || !containsText) return 23;
    POINT innerOrigin{0, 0};
    ClientToScreen(overlayHwnd, &innerOrigin);
    QPoint inside(innerOrigin.x + 25, innerOrigin.y + 25);
    POINT pt{inside.x(), inside.y()};
    const HWND initialTarget = WindowFromPoint(pt);
    qInfo("renderer=%s qt_target=%s game=%p overlay=%p", renderer.constData(),
          initialTarget == overlayHwnd ? "overlay" : initialTarget == gameHwnd ? "game" : "other",
          static_cast<void*>(gameHwnd), static_cast<void*>(overlayHwnd));
    bool qtWorks = initialTarget == overlayHwnd && click(gameHwnd, inside, overlayHwnd) &&
                   waitUntil([&] { return probe.left == 1 && !probe.showing(); });
    if (qtWorks) qtWorks = click(gameHwnd, inside, overlayHwnd) && waitUntil([&] { return probe.left == 2 && probe.showing(); });
    qInfo("qt_transparent_toggle=%s", qtWorks ? "PASS" : "FAIL");
    if (!probe.showing()) probe.leftClick();
    probe.left = probe.right = probe.hover = probe.wheel = 0;
    std::unique_ptr<InputSurface> input;
    HWND inputHwnd = overlayHwnd;
    if (!qtWorks) {
        input = std::make_unique<InputSurface>(probe, overlayHwnd);
        inputHwnd = input->hwnd();
        if (!inputHwnd) { qWarning("Cannot create transparent input window"); return 8; }
    }
    RECT overlayRect{};
    GetClientRect(overlayHwnd, &overlayRect);
    const int physicalWidth = overlayRect.right, physicalHeight = overlayRect.bottom;
    const QPoint positions[] = {QPoint(3, 3), QPoint(physicalWidth - 4, 4),
                                QPoint(4, physicalHeight - 4), QPoint(physicalWidth - 4, physicalHeight - 4),
                                QPoint(physicalWidth / 2, physicalHeight / 4)};
    for (int i = 0; i < 20; ++i) {
        const QPoint point(innerOrigin.x + positions[i % 5].x(), innerOrigin.y + positions[i % 5].y());
        if (!click(gameHwnd, point, inputHwnd) ||
            !waitUntil([&] { return probe.left == i * 2 + 1 && !probe.showing() && !root->property("textVisible").toBool(); })) {
            qWarning("Input hide failed at round %d", i);
            return 9;
        }
        if (i == 0) {
            QTest::qWait(100);
            const QImage hidden = overlay.grabWindow();
            if (hidden.isNull()) return 20;
            for (int y = 0; y < hidden.height(); ++y)
                for (int x = 0; x < hidden.width(); ++x)
                    if (hidden.pixelColor(x, y).alpha() != 0) return 21;
        }
        if (!click(gameHwnd, point, inputHwnd) ||
            !waitUntil([&] { return probe.left == i * 2 + 2 && probe.showing() && root->property("textVisible").toBool(); })) {
            qWarning("Input toggle failed at round %d", i);
            return 9;
        }
        if (GetForegroundWindow() != gameHwnd || shared->gameClicks != 0) return 10;
    }
    if (!click(gameHwnd, inside, inputHwnd, true) ||
        !waitUntil([&] { return probe.right == 1 && root->property("menuVisible").toBool(); })) return 11;
    if (shared->gameRightClicks != 0 || GetForegroundWindow() != gameHwnd) return 22;
    QMetaObject::invokeMethod(root, "closeMenu");
    if (!waitUntil([&] { return !root->property("menuVisible").toBool(); })) return 11;
    if (!click(gameHwnd, inside, inputHwnd) || !waitUntil([&] { return !probe.showing(); })) return 12;
    if (!click(gameHwnd, inside, inputHwnd, true) ||
        !waitUntil([&] { return probe.right == 2 && root->property("menuVisible").toBool(); })) return 13;
    if (shared->gameRightClicks != 0 || GetForegroundWindow() != gameHwnd) return 22;
    QMetaObject::invokeMethod(root, "closeMenu");
    if (!waitUntil([&] { return !root->property("menuVisible").toBool(); })) return 13;
    if (!click(gameHwnd, inside, inputHwnd) || !waitUntil([&] { return probe.showing(); })) return 14;
    if (!SetCursorPos(inside.x(), inside.y()) || GetForegroundWindow() != gameHwnd) return 18;
    QTest::qWait(30);
    INPUT scroll{};
    scroll.type = INPUT_MOUSE;
    scroll.mi.dwFlags = MOUSEEVENTF_WHEEL;
    scroll.mi.mouseData = WHEEL_DELTA;
    POINT actual{};
    if (!GetCursorPos(&actual) || actual.x != inside.x() || actual.y != inside.y() ||
        GetForegroundWindow() != gameHwnd || WindowFromPoint(actual) != inputHwnd || SendInput(1, &scroll, sizeof(scroll)) != 1 ||
        !waitUntil([&] { return probe.wheel == 1; })) return 18;
    const QPoint outside(origin.x + 15, origin.y + 65);
    if (!click(gameHwnd, outside, gameHwnd) || !waitUntil([&] { return shared->gameClicks == 1; })) return 15;
    INPUT key[2]{};
    key[0].type = key[1].type = INPUT_KEYBOARD;
    key[0].ki.wVk = key[1].ki.wVk = VK_SPACE;
    key[1].ki.dwFlags = KEYEVENTF_KEYUP;
    if (GetForegroundWindow() != gameHwnd || SendInput(2, key, sizeof(INPUT)) != 2 ||
        !waitUntil([&] { return shared->gameKeys >= 1; })) return 16;
    if (input) ShowWindow(input->hwnd(), SW_HIDE);
    overlay.hide();
    QTest::qWait(50);
    if (!click(gameHwnd, inside, gameHwnd) || !waitUntil([&] { return shared->gameClicks == 2; })) return 19;
    qInfo("input=%s PASS rounds=20 toggles=%d right=%d game_clicks=%ld game_right=%ld keys=%ld hover=%d wheel=%d focus=game",
          input ? "native_surface" : "qt", probe.left, probe.right, shared->gameClicks, shared->gameRightClicks,
          shared->gameKeys, probe.hover, probe.wheel);
    return probe.hover ? 0 : 17;
}

#include "OcrInputTest.moc"
