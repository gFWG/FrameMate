#include "desktop/WorkbenchWindow.h"
#include "desktop/AppComposition.h"
#include "desktop/WorkbenchViewModel.h"
#include "resources/SettingsStore.h"
#include <QQmlExtensionPlugin>
#include <QScreen>

Q_IMPORT_QML_PLUGIN(MyASRWorkbenchPlugin)

namespace myasr::desktop {
namespace {
std::unique_ptr<QWindow> createWorkbench(AppComposition& app, resources::SettingsStore& store,
                                         resources::ModelStore* models, OcrController* ocr) {
    auto window = std::make_unique<QQuickView>();
    window->setTitle(QStringLiteral("FrameMate 工作台"));
    window->setResizeMode(QQuickView::SizeRootObjectToView);
    auto* vm = new WorkbenchViewModel(app, store, models, ocr, window.get());
    window->setInitialProperties({{"vm", QVariant::fromValue(vm)}});
    window->loadFromModule("MyASR.Workbench", "Workbench");
    if (window->status() != QQuickView::Ready) {
        qWarning() << "Workbench load failed" << window->errors();
        return {};
    }

    // Closing hides the shell and releases its Loader. Minimizing for OCR
    // keeps the active form and all pending edits, including the theme.
    QObject::connect(window.get(), &QWindow::visibleChanged, vm, &WorkbenchViewModel::setActive);
    QObject::connect(window.get(), &QWindow::windowStateChanged, vm, [vm](Qt::WindowState state) {
        vm->setMinimized(state == Qt::WindowMinimized);
    });
    const auto* screen = window->screen();
    const auto available = screen ? screen->availableGeometry().size() : QSize(1245, 890);
    const QSize initial(qBound(1, available.width() * 9 / 10, 1000),
                        qBound(1, available.height() * 9 / 10, 700));
    window->setMinimumSize(initial.boundedTo({480, 400}));
    window->create();
    window->resize(initial);
    return window;
}
}

void installWorkbench(AppComposition& app, resources::SettingsStore& store,
                      resources::ModelStore* models, OcrController* ocr) {
    app.setSettingsFactory([&app, &store, models, ocr] {
        return createWorkbench(app, store, models, ocr);
    });
    QObject::connect(&store, &resources::SettingsStore::aboutToBeDestroyed, &app,
                     [&app] { app.setSettingsFactory({}); });
}
}
