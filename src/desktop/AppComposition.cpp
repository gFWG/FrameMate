#include "desktop/AppComposition.h"
#include "desktop/OverlayWindow.h"
#include "desktop/TrayIcon.h"
#include "resources/ModelStore.h"
#include "local/WhisperWorker.h"
#include "audio/Segmenter.h"
#include <QDir>
#include <QPointer>
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQmlEngine>
#include <QTimer>

static void initDesktopResources() { Q_INIT_RESOURCE(desktop_qml); }
using namespace myasr::desktop;

struct AppComposition::Impl {
    AppComposition& app;
    WorkerDispatch workers;
    Clock clock;
    QPointer<myasr::resources::ModelStore> models;
    SessionController controller;
    std::unique_ptr<myasr::local::WhisperWorker> local;
    std::unique_ptr<myasr::audio::WasapiCapture> capture;
    DesktopViewModel model;
    OverlayWindow overlay{model};
    TrayIcon tray;
    std::unique_ptr<QWindow> settings;
    lexicon::LexiconAnalyze analyzeWords;
    std::unique_ptr<lexicon::LexiconWorker> wordWorker;
    std::shared_ptr<const lexicon::VocabularyIndex> dictionary;
    DictVersion dictionaryVersion;
    QString tokenizerIssue;
    QTimer retry, inferenceTimer;
    std::optional<TurnKey> timedTurn;
    QTimer geometryTimer;
    std::optional<ScheduleRetry> scheduled;
    std::function<bool()> canFinish = []{ return true; };
    bool initialized{}, closing{}, placementRestored{}, settingsRepairRequired{};
    Impl(AppComposition& host, WorkerDispatch work, Clock time, DesktopQuery query,
         lexicon::LexiconAnalyze analyze)
        : app(host), workers(std::move(work)), clock(std::move(time)),
          controller(clock,[this]{
              QMetaObject::invokeMethod(&app,[this]{ apply(controller.consumeBatch()); },Qt::QueuedConnection);
          }), tray(model,[this](SessionInput input){ app.dispatch(std::move(input)); },std::move(query)),
          analyzeWords(std::move(analyze)) {
        inferenceTimer.setSingleShot(true);
        inferenceTimer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&inferenceTimer,&QTimer::timeout,&app,[this]{
            if(timedTurn) controller.inbox().checkInferenceDeadline(*timedTurn);
        });
        retry.setSingleShot(true);
        retry.setTimerType(Qt::PreciseTimer);
        QObject::connect(&retry,&QTimer::timeout,&app,[this]{
            if (!scheduled) return;
            auto timer = *scheduled;
            if (clock() < timer.due) { retry.start(delay(timer.due)); return; }
            scheduled.reset();
            app.dispatch(RetryDue{timer.session,timer.token});
        });
        QObject::connect(&model,&DesktopViewModel::requested,&app,[this](auto cmd){ command(cmd); });
        geometryTimer.setSingleShot(true);
        geometryTimer.setInterval(500);
        QObject::connect(&overlay,&OverlayWindow::placementChanged,&app,[this]{
            if (!closing) geometryTimer.start();
        });
        QObject::connect(&geometryTimer,&QTimer::timeout,&app,&AppComposition::geometryEdited);
    }
    int delay(TimePoint due) const {
        auto ms = std::chrono::ceil<std::chrono::milliseconds>(due-clock()).count();
        return int(std::clamp<std::int64_t>(ms,0,INT_MAX));
    }
    void command(DesktopViewModel::Command cmd) {
        if (closing) return;
        switch (cmd) {
        case DesktopViewModel::Previous: app.dispatch(Navigate{HistoryDirection::Previous}); break;
        case DesktopViewModel::Next: app.dispatch(Navigate{HistoryDirection::Next}); break;
        case DesktopViewModel::Live: app.dispatch(ReturnToLive{}); break;
        case DesktopViewModel::ToggleVisible: app.dispatch(Visibility{!controller.snapshot().visible}); break;
        case DesktopViewModel::Quit: app.dispatch(Exit{}); break;
        case DesktopViewModel::Settings:
            if (!settings) {
                auto window = std::make_unique<QQuickView>();
                window->setTitle(QStringLiteral("MyASR 设置"));
                window->setResizeMode(QQuickView::SizeRootObjectToView);
                window->setSource(QUrl("qrc:/desktop/SettingsEntry.qml"));
                window->resize(420,180);
                settings = std::move(window);
            }
            settings->showNormal();
            settings->raise();
            settings->requestActivate();
            break;
        }
    }
    void pumpLexicon() {
        const auto& history = controller.history();
        if (!dictionary || history.dictVersion() != dictionaryVersion || !tokenizerIssue.isEmpty() ||
            (wordWorker && wordWorker->busy())) return;
        const auto eligible = [](const HistoryEntry& entry) {
            return entry.language == "ja" && !entry.annotation;
        };
        const HistoryEntry* candidate = nullptr;
        if (const auto selected = history.selected()) {
            const auto* entry = history.find(*selected);
            if (entry && eligible(*entry)) candidate = entry;
        }
        if (!candidate) {
            const auto& entries = history.entries();
            const auto newest = std::find_if(entries.rbegin(), entries.rend(), eligible);
            if (newest != entries.rend()) candidate = &*newest;
        }
        if (!candidate) return;
        if (!wordWorker) {
            const auto directory = QDir(QCoreApplication::applicationDirPath()).filePath("resources/unidic");
            wordWorker = std::make_unique<lexicon::LexiconWorker>(directory, std::move(analyzeWords),
                [this](Annotated result, QString resourceError) {
                    if (closing) { app.checkFinished(); return; }
                    if (!resourceError.isEmpty()) tokenizerIssue = std::move(resourceError);
                    // Other analysis results can cross settings or history changes.
                    // The worker has already released the slot at this point.
                    app.dispatch(std::move(result));
                });
        }
        wordWorker->analyze(candidate->id, dictionaryVersion, candidate->originalUtf8, dictionary);
    }
    void apply(Effects effects) {
        for (auto& effect : effects) {
            if (auto p = std::get_if<SaveSettled>(&effect)) {
                emit app.saveSucceeded(p->id);
            } else if (auto p = std::get_if<SaveError>(&effect)) {
                emit app.saveFailed(p->id,QString::fromStdString(p->fieldOrError),p->clearMayRemainOnDisk);
            }
            if (auto p = std::get_if<InferenceStarted>(&effect)) {
                timedTurn=p->turn;
                inferenceTimer.start(delay(p->deadline));
            } else if (auto p = std::get_if<ScheduleRetry>(&effect)) {
                scheduled = *p;
                retry.start(delay(p->due));
            } else if (std::holds_alternative<CancelRetry>(effect)) {
                scheduled.reset();
                retry.stop();
            } else if (std::holds_alternative<CheckDesktop>(effect)) {
                tray.checkDesktop();
            } else if (!std::holds_alternative<AnnotateEntries>(effect)) {
                if (auto p=std::get_if<CancelRun>(&effect); p && timedTurn && timedTurn->run==p->run) {
                    inferenceTimer.stop();
                    timedTurn.reset();
                }
                if (auto p = std::get_if<CutAndDrain>(&effect)) {
                    QTimer::singleShot(delay(p->deadline),Qt::PreciseTimer,&app,[this,run=p->run]{
                        controller.inbox().checkDeadline(run);
                    });
                }
                if (workers) workers(effect,controller.inbox());
                else dispatchNative(effect);
            }
        }
        auto state = controller.snapshot();
        if (state.phase == Phase::Exiting) {
            if (!closing) {
                closing = true;
                overlay.clearWordHover();
                if (geometryTimer.isActive()) {
                    geometryTimer.stop();
                    emit app.geometryEdited();
                }
                emit app.exiting();
            }
            app.checkFinished();
            return;
        }
        if (!placementRestored && state.loaded) {
            placementRestored = true;
            if (state.display.geometry) overlay.restoreGeometry(*state.display.geometry);
        }
        emit app.sessionChanged();
        model.refresh(state,settingsRepairRequired);
        if (initialized) overlay.setVisible(state.visible);
        tray.refresh();
        pumpLexicon();
    }
    void returnUnused(RunKey run, Owner owner) {
        QMetaObject::invokeMethod(&app,[this,run,owner]{ app.dispatch(Released{run,owner}); },
                                  Qt::QueuedConnection);
    }
    void dispatchNative(const Effect& e) {
        if (capture) capture->dispatch(e);
        if (auto p = std::get_if<CancelRun>(&e)) {
            if (local) local->cancel(p->run);
        } else if (auto p = std::get_if<PrepareRoute>(&e)) {
            if (p->route == Route::Local && models) {
                using namespace myasr::resources;
                const auto run = p->run;
                models->acquire(run, QString::fromStdString(p->model),
                    [this,run]{return controller.inbox().initiatePreparation(run,[]{});},
                    [this,run,lang=p->language](AcquireResult result) {
                        if (result.status == AcquireStatus::Verified && result.lease) {
                            local->prepare(std::move(result.lease),lang);
                        } else {
                            if (result.status != AcquireStatus::Stale) app.dispatch(Failed{run,WaitReason::Model});
                            app.dispatch(Released{run,Owner::Route});
                        }
                    });
            } else {
                QMetaObject::invokeMethod(&app,[this,run=p->run,route=p->route] {
                    app.dispatch(Failed{run,route==Route::Local ? WaitReason::Model : WaitReason::Configuration});
                    app.dispatch(Released{run,Owner::Route});
                }, Qt::QueuedConnection);
            }
        } else if (!capture) {
            if (auto p=std::get_if<PrepareEndpoint>(&e)) returnUnused(p->run,Owner::Endpoint);
        }
    }
    void installNative() {
        if (workers || capture) return;
        using namespace myasr::audio;
        auto& inbox=controller.inbox();
        local=std::make_unique<myasr::local::WhisperWorker>(inbox);
        auto vad=QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral(MYASR_VAD_RELATIVE_PATH));
        capture=std::make_unique<WasapiCapture>(inbox,segmentationCallbacks(inbox,vad.toStdWString(),
            [this](Segment s){local->enqueue(std::move(s));}, [](Audio24){}, [](Cut){},
            [this](EndOfInput marker){local->end(marker);}));
    }
};
AppComposition::AppComposition(WorkerDispatch workers,Clock clock,DesktopQuery query,
                               lexicon::LexiconAnalyze analyze) {
    static const bool registered = []{
        initDesktopResources();
        QQuickStyle::setStyle("Basic");
        qmlRegisterUncreatableType<DesktopViewModel>("MyASR.Desktop",1,0,"Commands","Desktop commands");
        return true;
    }();
    Q_UNUSED(registered);
    QGuiApplication::setQuitOnLastWindowClosed(false);
    impl_ = std::make_unique<Impl>(*this,std::move(workers),std::move(clock),std::move(query),std::move(analyze));
}
AppComposition::~AppComposition() = default;
bool AppComposition::start(bool loadDefaults) {
    if (impl_->initialized) return true;
    impl_->model.refresh(snapshot(),impl_->settingsRepairRequired);
    if (!impl_->overlay.initialize()) return false;
    impl_->overlay.show();
    if (!impl_->tray.initialize()) return false;
    impl_->initialized = true;
    if (loadDefaults) dispatch(SettingsLoaded{});
    return true;
}
void AppComposition::dispatch(SessionInput input) {
    impl_->apply(impl_->controller.dispatch(std::move(input)));
}
QQuickView& AppComposition::overlay() { return impl_->overlay; }
SessionSnapshot AppComposition::snapshot() const { return impl_->controller.snapshot(); }
ResultInbox& AppComposition::inbox() { return impl_->controller.inbox(); }
Geometry AppComposition::geometry() const { return impl_->overlay.placement(); }
void AppComposition::setSettingsRepairRequired(bool required) {
    if (impl_->settingsRepairRequired == required) return;
    impl_->settingsRepairRequired = required;
    if (!impl_->closing) {
        impl_->model.refresh(snapshot(),required);
        impl_->tray.refresh();
    }
}
void AppComposition::setModelStore(myasr::resources::ModelStore* models) {
    using myasr::resources::ModelStore;
    impl_->models=models;
    if(!models) return;
    impl_->installNative();
    connect(models,&ModelStore::changed,this,&AppComposition::checkFinished);
    connect(models,&ModelStore::published,this,[this](QString id){
        dispatch(ConditionChanged{WaitReason::Model,id.toStdString()});
    });
    connect(this,&AppComposition::sessionChanged,models,[this,models]{
        const auto state=snapshot();
        models->setActiveModel(state.run && state.route==Route::Local ? QString::fromStdString(state.model) : QString{});
    });
    connect(this,&AppComposition::exiting,models,&ModelStore::shutdown);
}
void AppComposition::setDictionaryIndex(DictVersion version,
                                       std::shared_ptr<const lexicon::VocabularyIndex> index) {
    if (impl_->closing || !index || version <= impl_->dictionaryVersion) return;
    impl_->dictionaryVersion = version;
    impl_->dictionary = std::move(index);
    impl_->model.setDictionary(version, impl_->dictionary);
}
QString AppComposition::tokenizerIssue() const { return impl_->tokenizerIssue; }
void AppComposition::setSettingsWindow(std::unique_ptr<QWindow> window) { impl_->settings = std::move(window); }
void AppComposition::setCanFinish(std::function<bool()> predicate) { impl_->canFinish = std::move(predicate); }
void AppComposition::checkFinished() {
    if (impl_->closing && snapshot().outstandingOwners == 0 && impl_->canFinish() &&
        (!impl_->models || !impl_->models->pending()) && (!impl_->wordWorker || !impl_->wordWorker->busy()))
        QCoreApplication::quit();
}
