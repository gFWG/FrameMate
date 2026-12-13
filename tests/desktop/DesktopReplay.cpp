#include "desktop/AppComposition.h"
#include "desktop/DesktopViewModel.h"
#include <QGuiApplication>
#include <QColor>
#include <QDir>
#include <algorithm>
#include <QScreen>
#include <QScopeGuard>
#include <QStyleHints>
#include <QQuickItem>
#include <QtTest>
#include <windows.h>
#include <wtsapi32.h>
using namespace myasr::desktop;

class DesktopReplay : public QObject {
    Q_OBJECT
public:
    bool foregroundUnavailable = false;
private slots:
    void menuWorkbench() {
        AppComposition app({}, std::chrono::steady_clock::now, []{ return false; });
        QVERIFY(app.start());
        auto window = std::make_unique<QWindow>();
        auto* workbench = window.get();
        app.setSettingsWindow(std::move(window));
        auto& overlay = app.overlay();
        QTRY_VERIFY(overlay.isExposed());
        auto* menu = overlay.rootObject()->findChild<QObject*>("captionMenu");
        auto* item = overlay.rootObject()->findChild<QQuickItem*>("settingsMenuItem");
        QSignalSpy commands(&app.desktop(), &DesktopViewModel::requested);
        QVERIFY(menu);
        QVERIFY(item);
        bool deliveredWhileClosed = true;
        connect(&app.desktop(), &DesktopViewModel::requested, this, [&](DesktopViewModel::Command command) {
            if (command == DesktopViewModel::Settings)
                deliveredWhileClosed = deliveredWhileClosed && menu->property("dismissalComplete").toBool()
                                       && !menu->property("visible").toBool();
        });
        const auto openMenu = [&] {
            QTest::mouseClick(&overlay, Qt::RightButton, {}, QPoint(overlay.width() - 8, overlay.height() - 8));
            return QTest::qWaitFor([&] {
                return item->isVisible() && item->window() && item->window() != &overlay;
            }, 5000);
        };
        const auto chooseWorkbench = [&] {
            auto* popup = item->window();
            const auto rect = QRectF(item->mapToScene(QPointF()), item->size());
            QTest::mouseClick(popup, Qt::LeftButton, {}, rect.center().toPoint());
        };
        QVERIFY2(openMenu(), "Initial menu opening failed");
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        QTRY_VERIFY(menu->property("dismissalComplete").toBool());
        QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 50);
        QVERIFY2(openMenu(), "Menu reopening after dismissal failed");
        chooseWorkbench();
        QTRY_COMPARE(commands.size(), 1);
        QTRY_VERIFY(workbench->isVisible());
        workbench->showMaximized();
        QTRY_VERIFY(workbench->windowStates().testFlag(Qt::WindowMaximized));
        QVERIFY2(openMenu(), "Menu reopening with maximized workbench failed");
        chooseWorkbench();
        QTRY_COMPARE(commands.size(), 2);
        QTRY_VERIFY(workbench->windowStates().testFlag(Qt::WindowMaximized));
        workbench->setWindowStates(Qt::WindowMaximized | Qt::WindowMinimized);
        QTRY_VERIFY(workbench->windowStates().testFlag(Qt::WindowMinimized));
        QVERIFY2(openMenu(), "Menu reopening with minimized workbench failed");
        chooseWorkbench();
        QTRY_COMPARE(commands.size(), 3);
        QTRY_VERIFY(!workbench->windowStates().testFlag(Qt::WindowMinimized));
        QVERIFY(workbench->windowStates().testFlag(Qt::WindowMaximized));
        QVERIFY(deliveredWhileClosed);
    }
    void menuWorkbenchForeground() {
        AppComposition app({}, std::chrono::steady_clock::now, []{ return false; });
        QVERIFY(app.start());
        auto window = std::make_unique<QWindow>();
        auto* workbench = window.get();
        workbench->resize(400, 250);
        app.setSettingsWindow(std::move(window));
        workbench->show();
        QTRY_VERIFY(workbench->isExposed());
        QWindow cover;
        cover.resize(500, 350);
        cover.setPosition(workbench->position());
        cover.show();
        QTRY_VERIFY(cover.isExposed());
        const auto coverHwnd = reinterpret_cast<HWND>(cover.winId());
        SetForegroundWindow(coverHwnd);
        if (!QTest::qWaitFor([&]{ return GetForegroundWindow() == coverHwnd; }, 500)) {
            foregroundUnavailable = true;
            QSKIP("Windows did not grant foreground activation to the covering window.");
        }
        auto& overlay = app.overlay();
        QTRY_VERIFY(overlay.isExposed());
        auto* item = overlay.rootObject()->findChild<QQuickItem*>("settingsMenuItem");
        QVERIFY(item);
        QTest::mouseClick(&overlay, Qt::RightButton, {}, QPoint(overlay.width() - 8, overlay.height() - 8));
        QTRY_VERIFY(item->isVisible() && item->window() && item->window() != &overlay);
        auto* popup = item->window();
        const auto rect = QRectF(item->mapToScene(QPointF()), item->size());
        QTest::mouseClick(popup, Qt::LeftButton, {}, rect.center().toPoint());
        const auto workbenchHwnd = reinterpret_cast<HWND>(workbench->winId());
        QTRY_COMPARE(GetForegroundWindow(), workbenchHwnd);
    }
    void menuExit_data() {
        QTest::addColumn<bool>("toolbar");
        QTest::addColumn<int>("screenIndex");
        const auto screens = QGuiApplication::screens();
        for (int i = 0; i < screens.size(); ++i) {
            for (const bool toolbar : {false, true}) {
                const auto name = QString("screen-%1-%2").arg(i).arg(toolbar ? "toolbar" : "right-click").toUtf8();
                QTest::newRow(name.constData()) << toolbar << i;
            }
        }
    }
    void menuExit() {
        QFETCH(bool, toolbar);
        QFETCH(int, screenIndex);
        const auto screens = QGuiApplication::screens();
        QVERIFY(screenIndex >= 0 && screenIndex < screens.size());
        auto* targetScreen = screens.at(screenIndex);
        QTest::failOnWarning(QRegularExpression(".*External WM_DESTROY.*"));
        AppComposition app({},std::chrono::steady_clock::now,[]{ return false; });
        bool cleanupDone = false;
        app.setCanFinish([&]{ return cleanupDone; });
        QSignalSpy finished(&app,&AppComposition::shutdownFinished);
        QVERIFY(app.start(false));
        auto& overlay = app.overlay();
        SessionSettings config;
        config.display.geometry = Geometry{targetScreen->name().toStdString(), 20, 16, 420};
        app.inbox().post(SettingsLoaded{config});
        QTRY_VERIFY(app.snapshot().loaded);
        QTRY_COMPARE(overlay.screen(), targetScreen);
        QVERIFY(!overlay.close());
        QVERIFY(!app.snapshot().visible);
        app.dispatch(Visibility{true});
        QTRY_VERIFY(overlay.isExposed());
        QCOMPARE(overlay.screen(), targetScreen);
        if (toolbar) {
            auto* button = overlay.rootObject()->findChild<QQuickItem*>("captionMenuButton");
            QVERIFY(button);
            const auto point = button->mapToScene(button->boundingRect().center()).toPoint();
            QTest::mouseMove(&overlay, point);
            QTRY_VERIFY(button->isVisible());
            QTest::mouseClick(&overlay, Qt::LeftButton, {}, point);
        } else {
            QTest::mouseClick(&overlay, Qt::RightButton, {}, QPoint(overlay.width() - 8, overlay.height() - 8));
        }
        auto* quit = overlay.rootObject()->findChild<QQuickItem*>("quitMenuItem");
        QVERIFY(quit);
        QTRY_VERIFY(quit->isVisible() && quit->window() && quit->window() != &overlay);
        auto* menuWindow = quit->window();
        QTRY_VERIFY(menuWindow->isExposed());
        QCOMPARE(menuWindow->screen(), targetScreen);
        {
            const auto menuHwnd = reinterpret_cast<HWND>(menuWindow->winId());
            const auto overlayHwnd = reinterpret_cast<HWND>(overlay.winId());
            const auto monitor = MonitorFromWindow(overlayHwnd, MONITOR_DEFAULTTONULL);
            QVERIFY(monitor);
            QCOMPARE(MonitorFromWindow(menuHwnd, MONITOR_DEFAULTTONULL), monitor);
            RECT client{};
            QVERIFY(GetClientRect(menuHwnd, &client));
            QCOMPARE(menuWindow->transientParent(), &overlay);
            QVERIFY(GetWindowLongPtrW(menuHwnd, GWL_EXSTYLE) & WS_EX_TOPMOST);
            QVERIFY(GetWindowLongPtrW(menuHwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE);
            for (const auto* name : {"hideMenuItem", "settingsMenuItem", "quitMenuItem"}) {
                auto* item = overlay.rootObject()->findChild<QQuickItem*>(name);
                QVERIFY(item);
                QVERIFY(item->isVisible());
                const auto itemRect = QRectF(item->mapToScene(QPointF()), item->size());
                const auto scale = menuWindow->devicePixelRatio();
                QVERIFY2(itemRect.left() * scale >= client.left && itemRect.top() * scale >= client.top &&
                         itemRect.right() * scale <= client.right && itemRect.bottom() * scale <= client.bottom, name);
                for (const qreal y : {item->height() / 2, item->height() - 2}) {
                    const QPointF position = item->mapToScene(QPointF(item->width() / 2, y));
                    POINT point{qRound(position.x() * scale), qRound(position.y() * scale)};
                    QVERIFY(ClientToScreen(menuHwnd, &point));
                    const auto hit = WindowFromPoint(point);
                    QVERIFY2(hit == menuHwnd || IsChild(menuHwnd, hit), name);
                }
            }
        }
        if (!toolbar) QVERIFY(menuWindow->geometry().intersects(overlay.geometry()));
        const auto screenshots = qEnvironmentVariable("MYASR_UI_SCREENSHOTS");
        if (!screenshots.isEmpty()) {
            // Capture the composed desktop pixels so a topmost overlay cannot mask a broken menu in this check.
            QTest::qWait(100);
            auto* screen = menuWindow->screen();
            const auto rect = menuWindow->geometry().translated(-screen->geometry().topLeft());
            QVERIFY(screen->grabWindow(0, rect.x(), rect.y(), rect.width(), rect.height())
                        .save(QDir(screenshots).filePath(QString("overlay-menu-screen-%1-%2.png")
                            .arg(screenIndex).arg(toolbar ? "toolbar" : "right-click"))));
        }
        QVERIFY(menuWindow->isVisible());
        const auto quitRect = QRectF(quit->mapToScene(QPointF()), quit->size());
        QVERIFY(QRectF(QPointF(), menuWindow->size()).contains(quitRect));
        QVERIFY(menuWindow->screen()->availableGeometry().contains(menuWindow->geometry()));
        QTest::mouseClick(menuWindow, Qt::LeftButton, {}, quitRect.center().toPoint());
        QTRY_COMPARE(app.snapshot().phase, Phase::Exiting);
        QVERIFY(!overlay.isVisible());
        QCOMPARE(finished.size(), 0);
        cleanupDone = true;
        app.checkFinished();
        QCOMPARE(finished.size(), 1);
        app.dispatch(Exit{});
        QCOMPARE(finished.size(), 1);
    }
    void nonactivation() {
        AppComposition app;
        QVERIFY(app.start());
        HWND hwnd = reinterpret_cast<HWND>(app.overlay().winId());
        auto style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        QVERIFY(style & WS_EX_NOACTIVATE);
        QVERIFY(style & WS_EX_TOOLWINDOW);
        QCOMPARE(SendMessageW(hwnd, WM_MOUSEACTIVATE, 0, MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN)),
                 LRESULT(MA_NOACTIVATE));
    }
    void savedPlacement() {
        AppComposition app({},std::chrono::steady_clock::now,[]{ return false; });
        QVERIFY(app.start(false));
        SessionSettings config;
        config.display.geometry = Geometry{app.overlay().screen()->name().toStdString(),20,16,420};
        app.inbox().post(SettingsLoaded{config});
        QTRY_VERIFY(app.snapshot().loaded);
        QCOMPARE(app.overlay().width(),420);
        QCOMPARE(app.geometry().leftDip,20.);
        QCOMPARE(app.geometry().bottomGapDip,16.);
        QSignalSpy edits(&app,&AppComposition::geometryEdited);
        auto hwnd = reinterpret_cast<HWND>(app.overlay().winId());
        SendMessageW(hwnd,WM_ENTERSIZEMOVE,0,0);
        app.overlay().setY(app.overlay().screen()->availableGeometry().top()+20);
        app.overlay().resize(315,app.overlay().height());
        const QRect dragging = app.overlay().geometry();
        config.display.fontSizePt = 72;
        app.dispatch(SettingsCommitted{1,1,config});
        QTRY_VERIFY(app.overlay().rootObject()->property("desiredHeight").toReal()>dragging.height());
        QTest::qWait(60);
        QCOMPARE(app.overlay().geometry(),dragging);
        SendMessageW(hwnd,WM_EXITSIZEMOVE,0,0);
        QTRY_VERIFY(app.overlay().height()>dragging.height());
        QCOMPARE(app.overlay().width(),315);
        QCOMPARE(app.overlay().geometry().top(),dragging.top());
        SendMessageW(hwnd,WM_EXITSIZEMOVE,0,0);
        QCOMPARE(edits.count(),0);
        QTRY_COMPARE(edits.count(),1);
        SendMessageW(hwnd,WM_EXITSIZEMOVE,0,0);
        app.dispatch(Exit{});
        QCOMPARE(edits.count(),2);
    }
    void mediaRepair() {
        AppComposition app([](const Effect& effect, ResultInbox& inbox) {
            if (const auto* p = std::get_if<PrepareEndpoint>(&effect))
                inbox.post(EndpointReady{p->run,{1,48000,2,SampleEncoding::Float,32,32,3,8}});
            else if (const auto* p = std::get_if<PrepareProcessor>(&effect))
                inbox.post(Failed{p->run,WaitReason::MediaFoundation});
            else if (const auto* p = std::get_if<CancelRun>(&effect))
                for (auto owner : {Owner::Endpoint, Owner::Processor, Owner::Route})
                    inbox.post(Released{p->run,owner});
        }, std::chrono::steady_clock::now, []{ return true; });
        QVERIFY(app.start());
        QTRY_COMPARE(app.snapshot().wait, WaitReason::MediaFoundation);
        auto* status = app.overlay().rootObject()->findChild<QQuickItem*>("overlayStatus");
        QVERIFY(status);
        QCOMPARE(status->property("color").value<QColor>(), QColor("#ff8179"));
        const auto children = app.overlay().rootObject()->findChildren<QQuickItem*>();
        QVERIFY(std::any_of(children.begin(), children.end(), [](const QQuickItem* item) {
            return item->isVisible() && item->property("text").toString().contains(QStringLiteral("修复媒体组件"));
        }));
    }
    void cloudIndicator() {
        const auto now = std::chrono::steady_clock::now();
        int prepares = 0;
        AppComposition app([&](const Effect& effect, ResultInbox& inbox) {
            if (std::holds_alternative<PrepareRoute>(effect))
                ++prepares;
            else if (const auto* p = std::get_if<CancelRun>(&effect))
                for (auto owner : {Owner::Endpoint, Owner::Route})
                    inbox.post(Released{p->run,owner});
        }, [now]{return now;}, []{return true;});
        QVERIFY(app.start(false));
        auto* root = app.overlay().rootObject();
        auto* status = root->findChild<QQuickItem*>("overlayStatus");
        auto* dot = root->findChild<QQuickItem*>("statusDot");
        QVERIFY(status && dot);
        SessionSettings settings;
        settings.route = Route::CloudRealtime;
        settings.cloudKey = "fixture";
        app.dispatch(SettingsLoaded{settings});
        app.dispatch(DesktopAvailable{true});
        QCOMPARE(status->property("text").toString(), QStringLiteral("正在准备"));
        app.dispatch(Failed{*app.snapshot().run,WaitReason::Credentials});
        QCOMPARE(status->property("text").toString(), QStringLiteral("检查密钥"));
        QCOMPARE(dot->property("color").value<QColor>(), QColor("#ff8179"));
        QTRY_COMPARE(app.snapshot().outstandingOwners, size_t(0));
        QCOMPARE(prepares, 1);

        settings.cloudKey = "replacement";
        app.dispatch(SettingsCommitted{1,1,settings,KeyEdit::Set});
        for (int i = 0; i <= 3; ++i) {
            QVERIFY(app.snapshot().run);
            app.dispatch(Failed{*app.snapshot().run,WaitReason::Network});
            QTRY_COMPARE(app.snapshot().outstandingOwners, size_t(0));
            if (i < 3) {
                QCOMPARE(status->property("text").toString(), QStringLiteral("重连中"));
                QCOMPARE(dot->property("color").value<QColor>(), QColor("#ffb347"));
                app.dispatch(ConditionChanged{WaitReason::Network});
            }
        }
        QCOMPARE(status->property("text").toString(), QStringLiteral("重连已停止"));
        QCOMPARE(dot->property("color").value<QColor>(), QColor("#ff8179"));
        QCOMPARE(prepares, 5);
        app.dispatch(Exit{});
    }
    void review() { runReview(false); }
    void foregroundClick() { runReview(true); }
private:
    void runReview(bool verifyForeground) {
        ResultInbox* inbox = nullptr;
        RunKey run;
        int starts = 0;
        auto workers = [&](const Effect& effect, ResultInbox& queue) {
            inbox = &queue;
            if (auto* p = std::get_if<PrepareEndpoint>(&effect)) {
                queue.post(EndpointReady{p->run, {1,16000,1,SampleEncoding::SignedPcm,16,16,0,2},
                    "播放设备 A (Realtek High Definition Audio — USB Stereo Loudspeakers)"});
            } else if (auto* p = std::get_if<PrepareRoute>(&effect)) {
                queue.post(RouteReady{p->run});
                queue.post(RouteReady{p->run});
            } else if (auto* p = std::get_if<PrepareProcessor>(&effect)) {
                queue.post(ProcessorReady{p->run});
            } else if (auto* p = std::get_if<StartCapture>(&effect)) {
                run = p->run;
                QVERIFY(queue.initiateCaptureStart(run, [&]{ ++starts; }));
                queue.post(Started{run});
            } else if (auto* p = std::get_if<CancelRun>(&effect)) {
                for (auto owner : {Owner::Endpoint, Owner::Processor, Owner::Route})
                    queue.post(Released{p->run, owner});
            }
        };
        std::optional<bool> state;
        AppComposition app(workers, std::chrono::steady_clock::now, [&]{ return state; });
        QVERIFY(app.start());
        HWND callback{};
        EnumThreadWindows(GetCurrentThreadId(),[](HWND hwnd,LPARAM out)->BOOL {
            wchar_t name[80]{};
            GetClassNameW(hwnd,name,80);
            if (wcscmp(name,L"MyASR.TrayWindow")!=0) return TRUE;
            *reinterpret_cast<HWND*>(out) = hwnd;
            return FALSE;
        },reinterpret_cast<LPARAM>(&callback));
        QVERIFY(callback);
        DWORD session{};
        QVERIFY(ProcessIdToSessionId(GetCurrentProcessId(), &session));
        state = true;
        SendMessageW(callback, WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK, session + 1);
        QCoreApplication::processEvents();
        QCOMPARE(starts, 0);
        SendMessageW(callback, WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK, session);
        QTRY_COMPARE(starts, 1);
        QTRY_VERIFY(([&] {
            const auto items = app.overlay().rootObject()->findChildren<QQuickItem*>();
            return std::any_of(items.cbegin(), items.cend(), [](const QQuickItem* item) {
                return item->property("text").toString().contains(QStringLiteral("播放设备 A"));
            });
        })());
        auto final = [&](unsigned seq, const char* text) {
            QVERIFY(inbox->publish(Open{{run,seq},{1,16000,seq},"ja"}));
            QVERIFY(inbox->publish(Final{{run,seq},{1,16000,seq,seq+1},text}));
        };
        final(1,"A"); final(2,"B"); final(3,"C");
        auto* main = app.overlay().rootObject()->findChild<QObject*>("mainText");
        auto* previous = app.overlay().rootObject()->findChild<QQuickItem*>("previous");
        QVERIFY(main && previous);
        QTRY_COMPARE(main->property("text").toString(), QString("C"));
        auto* indicator = app.overlay().rootObject()->findChild<QQuickItem*>("overlayStatus");
        QVERIFY(indicator);
        const auto deviceName = QStringLiteral("播放设备 A (Realtek High Definition Audio — USB Stereo Loudspeakers)");
        QCOMPARE(indicator->property("text").toString(), deviceName);
        auto* dot = app.overlay().rootObject()->findChild<QQuickItem*>("statusDot");
        QVERIFY(dot);
        QCOMPARE(dot->property("color").value<QColor>(), QColor("#7ce5a1"));
        const auto normalWidth = app.overlay().width();
        app.overlay().resize(260, app.overlay().height());
        QTRY_VERIFY(indicator->property("truncated").toBool());
        QCOMPARE(indicator->property("text").toString(), deviceName);
        const auto screenshots = qEnvironmentVariable("MYASR_UI_SCREENSHOTS");
        if (!screenshots.isEmpty()) {
            QVERIFY(app.overlay().grabWindow().save(QDir(screenshots).filePath("overlay-narrow.png")));
        }
        app.overlay().resize(normalWidth, app.overlay().height());
        QTRY_VERIFY(!indicator->property("truncated").toBool());
        auto clickPoint = [&](QQuickItem* item) {
            const QPoint p = (item->mapToScene(item->boundingRect().center()) *
                              app.overlay().devicePixelRatio()).toPoint();
            return MAKELPARAM(p.x(),p.y());
        };
        auto overlayHwnd = reinterpret_cast<HWND>(app.overlay().winId());
        auto click = [&](QQuickItem* item) {
            const auto coords = clickPoint(item);
            SendMessageW(overlayHwnd,WM_MOUSEMOVE,0,coords);
            SendMessageW(overlayHwnd,WM_LBUTTONDOWN,MK_LBUTTON,coords);
            SendMessageW(overlayHwnd,WM_LBUTTONUP,0,coords);
        };
        if (verifyForeground) {
            auto editorHwnd = CreateWindowExW(0,L"STATIC",L"MyASR replay editor",WS_OVERLAPPEDWINDOW,
                                              0,0,180,120,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            QVERIFY(editorHwnd);
            const auto closeEditor = qScopeGuard([&]{ DestroyWindow(editorHwnd); });
            auto edit = CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE,0,0,100,30,
                                        editorHwnd,nullptr,GetModuleHandleW(nullptr),nullptr);
            QVERIFY(edit);
            ShowWindow(editorHwnd,SW_SHOWNOACTIVATE);
            SetForegroundWindow(editorHwnd);
            if (!QTest::qWaitFor([&]{ return GetForegroundWindow() == editorHwnd; }, 500)) {
                foregroundUnavailable = true;
                QSKIP("Windows did not grant foreground activation to the owned editor.");
            }
            SetFocus(edit);
            QCOMPARE(GetForegroundWindow(), editorHwnd);
            QCOMPARE(GetFocus(), edit);
            click(previous);
            QTRY_COMPARE(main->property("text").toString(), QString("B"));
            QCOMPARE(GetForegroundWindow(), editorHwnd);
            QCOMPARE(GetFocus(), edit);
            return;
        }
        click(previous);
        QTRY_COMPARE(main->property("text").toString(), QString("B"));
        final(4,"D");
        auto* preview = app.overlay().rootObject()->findChild<QObject*>("previewText");
        QVERIFY(preview);
        QTRY_COMPARE(preview->property("text").toString(), QString("D"));
        QCOMPARE(main->property("text").toString(), QString("B"));
        auto* returnLive = app.overlay().rootObject()->findChild<QQuickItem*>("returnLive");
        QVERIFY(returnLive);
        QTRY_VERIFY(returnLive->isEnabled());
        if (!screenshots.isEmpty()) {
            QTest::mouseMove(&app.overlay(), returnLive->mapToScene(returnLive->boundingRect().center()).toPoint());
            QTRY_VERIFY(returnLive->isVisible());
            QTest::qWait(100);
            QVERIFY(app.overlay().grabWindow().save(QDir(screenshots).filePath("overlay-history.png")));
        }
        click(returnLive);
        QTRY_COMPARE(main->property("text").toString(), QString("D"));
        QVERIFY(!app.snapshot().captions.selected);
        click(previous);
        QTRY_COMPARE(main->property("text").toString(), QString("C"));
        click(previous);
        QTRY_COMPARE(main->property("text").toString(), QString("B"));
        auto* next = app.overlay().rootObject()->findChild<QQuickItem*>("next");
        QVERIFY(next);
        click(next);
        QTRY_COMPARE(main->property("text").toString(), QString("C"));
        click(next);
        QTRY_COMPARE(main->property("text").toString(), QString("D"));
        QVERIFY(!app.snapshot().captions.selected);
        QTest::qWait(100);
        auto holdPoint = previous->mapToScene(previous->boundingRect().center()).toPoint();
        QTest::mousePress(&app.overlay(), Qt::LeftButton, {}, holdPoint);
        QVERIFY(previous->property("down").toBool());
        QTRY_COMPARE(main->property("text").toString(), QString("A"));
        QTest::mouseRelease(&app.overlay(), Qt::LeftButton, {}, holdPoint);
        QCOMPARE(starts, 1);
        app.overlay().setY(app.overlay().screen()->availableGeometry().top()+20);
        auto top = app.overlay().geometry().top();
        const std::string longText(2500,'x');
        final(5,longText.c_str());
        QTRY_COMPARE(preview->property("text").toString().size(), 2500);
        app.overlay().resize(310,app.overlay().height());
        QTRY_VERIFY(app.overlay().height() > 200);
        QCOMPARE(app.overlay().geometry().top(),top);
        QVERIFY(main->property("height").toReal()>0);
        QVERIFY(next->mapToScene(next->boundingRect().center()).y()<app.overlay().height());
        for (unsigned seq : {6u,7u}) {
            QVERIFY(inbox->publish(Open{{run,seq},{1,16000,seq},"ja"}));
            auto reason = seq == 6 ? GapReason::Timeout : GapReason::RecognitionFailed;
            QVERIFY(inbox->publish(Gap{{run,seq},SourceSpan{1,16000,seq,seq+1},reason}));
        }
        final(8,"Still running");
        const auto labels = app.overlay().rootObject()->findChildren<QQuickItem*>();
        QTRY_VERIFY(app.snapshot().droppedSegments == 2);
        QVERIFY(std::none_of(labels.begin(), labels.end(), [](const auto* item) {
            return item->isVisible() && item->property("text").toString().contains(QStringLiteral("已跳过"));
        }));
        SendMessageW(callback, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK, session);
        QVERIFY(!app.snapshot().desktopAvailable);
        app.overlay().close();
        QVERIFY(!app.snapshot().visible);
        SendMessageW(callback, WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK, session);
        QVERIFY(!app.snapshot().visible);
        QCOMPARE(starts, 1);
        app.dispatch(Visibility{true});
        QTRY_COMPARE(starts, 2);
        SendMessageW(callback,WM_POWERBROADCAST,PBT_APMSUSPEND,0);
        QVERIFY(!app.snapshot().desktopAvailable);
        SendMessageW(callback,WM_POWERBROADCAST,PBT_APMRESUMEAUTOMATIC,0);
        QTRY_COMPARE(starts,3);
        QTRY_VERIFY(app.snapshot().phase == Phase::Running);
        const auto resumed = app.snapshot().run;
        SendMessageW(callback,WM_POWERBROADCAST,PBT_APMRESUMESUSPEND,0);
        QCOMPARE(app.snapshot().run,resumed);
        QCoreApplication::processEvents();
        QCOMPARE(starts,3);
        state = false;
        SendMessageW(callback,WM_POWERBROADCAST,PBT_APMRESUMESUSPEND,0);
        QVERIFY(!app.snapshot().desktopAvailable);
    }
};
int main(int argc, char** argv) {
    QGuiApplication app(argc,argv);
    app.setAttribute(Qt::AA_Use96Dpi);
    DesktopReplay replay;
    const int result = QTest::qExec(&replay,argc,argv);
    // Surface the separate foreground proof as skipped in CTest as well as QtTest.
    if (result == 0 && replay.foregroundUnavailable &&
        (app.arguments().value(1) == "foregroundClick" || app.arguments().value(1) == "menuWorkbenchForeground"))
        return 77;
    return result;
}
#include "DesktopReplay.moc"
