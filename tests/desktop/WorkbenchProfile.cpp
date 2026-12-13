// Optional interactive probe. Each invocation uses an empty temporary profile
// and measures actual presented Qt frames without reading the user's settings.
#include "desktop/AppRuntime.h"
#include "desktop/DesktopViewModel.h"
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQuickItem>
#include <QTemporaryDir>
#include <QTest>
#include <windows.h>
#include <psapi.h>
#include <cstdio>

using namespace myasr::desktop;

static double privateMiB() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m))
        return -1;
    return double(m.PrivateUsage) / (1024 * 1024);
}

static quint64 cpuTime() {
    FILETIME created{}, exited{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](FILETIME t) { return (quint64(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return ticks(kernel) + ticks(user);
}

static QQuickView* workbench() {
    for (auto* window : QGuiApplication::topLevelWindows()) {
        auto* view = qobject_cast<QQuickView*>(window);
        if (view && view->rootObject() && view->rootObject()->objectName() == "workbench")
            return view;
    }
    return nullptr;
}

int main(int argc, char** argv) {
    QElapsedTimer timer;
    timer.start();
    QGuiApplication gui(argc, argv);
    QTemporaryDir profile;
    if (!profile.isValid()) return 1;
    AppRuntime runtime(profile.path(), true, myasr::net::makeWinHttpTransport());
    auto& app = runtime.app();
    double startup = -1;
    QObject::connect(&app.overlay(), &QQuickWindow::frameSwapped, &gui, [&] {
        if (startup < 0) startup = timer.nsecsElapsed() / 1e6;
    }, Qt::QueuedConnection);
    if (!runtime.start() || !QTest::qWaitFor([&] { return startup >= 0 && runtime.settings().ready(); }, 10000))
        return 2;
    QTest::qWait(500);
    const auto before = privateMiB();
    const auto cpuStart = cpuTime();
    const auto wallStart = timer.nsecsElapsed();
    QTest::qWait(1000);
    const double cpu = (cpuTime() - cpuStart) * 10000.0 / (timer.nsecsElapsed() - wallStart);
    std::printf("startup_ms,cycle,open_ms,before_mib,open_mib,closed_mib,idle_one_core_pct\n");
    for (int i = 1; i <= 20; ++i) {
        double elapsed = -1;
        QElapsedTimer open;
        open.start();
        app.desktop().command(DesktopViewModel::Settings);
        auto* view = workbench();
        if (!view) return 3;
        QObject receiver;
        QObject::connect(view, &QQuickWindow::frameSwapped, &receiver, [&] {
            if (elapsed < 0) elapsed = open.nsecsElapsed() / 1e6;
        }, Qt::QueuedConnection);
        view->update();
        if (!QTest::qWaitFor([&] { return elapsed >= 0; }, 5000)) return 4;
        QTest::qWait(60);
        const auto visible = privateMiB();
        view->close();
        QTest::qWait(80);
        if (view->isVisible()) return 5;
        std::printf("%.3f,%d,%.3f,%.3f,%.3f,%.3f,%.3f\n",
                    startup, i, elapsed, before, visible, privateMiB(), cpu);
    }
    app.desktop().command(DesktopViewModel::Quit);
    return QTest::qWaitFor([&] { return app.finished(); }, 10000) ? 0 : 6;
}
