#include "desktop/AppComposition.h"
#include "desktop/OverlayWindow.h"
#include "desktop/OcrController.h"
#include "desktop/TrayIcon.h"
#include "resources/ModelStore.h"
#include "cloud/FileTranscriber.h"
#include "cloud/RealtimeTranscriber.h"
#include <atomic>
#include "resources/ThreadReturn.h"
#include "audio/Segmenter.h"
#include <QDir>
#include <QEventLoop>
#include <QPointer>
#include <QGuiApplication>
#include <QIcon>
#include <QQuickItem>
#include <QQuickStyle>
#include <QStyleHints>
#include <QQmlEngine>
#include <QTimer>
#include <windows.h>

static void initDesktopResources() { Q_INIT_RESOURCE(desktop_qml); }
using namespace myasr::desktop;

struct AppComposition::Impl {
    AppComposition& app;
    WorkerDispatch workers;
    Clock clock;
    QPointer<myasr::resources::ModelStore> models;
    SessionController controller;
    // Only prepare the next owner after the controller consumes all real Released receipts.
    // Processor callbacks pin the immutable route binding while enqueueing under admission.
    struct Binding {
        RunKey run;
        std::unique_ptr<myasr::local::WhisperWorker> local;
        std::unique_ptr<myasr::cloud::FileTranscriber> file;
        std::unique_ptr<myasr::cloud::RealtimeTranscriber> realtime;
    };
    std::unique_ptr<net::Transport> defaultWire;
    net::Transport* wire{};
    local::EngineFactory engine;
    std::atomic<std::shared_ptr<Binding>> binding;
    CaptureDispatch capture;
    std::shared_ptr<Binding> retiring;
    std::function<void()> finalCleanup;
    bool servicesReturning{};
    bool returningCapture{},captureReturned{},shutdownComplete{};
    DesktopViewModel model;
    OverlayWindow overlay{model};
    OcrController ocr{model};
    TrayIcon tray;
    bool waitingMode{},initialVoice{},resumeVoice{};
    std::unique_ptr<QWindow> settings;
    std::function<std::unique_ptr<QWindow>()> settingsFactory;
    lexicon::LexiconAnalyze analyzeWords;
    std::unique_ptr<lexicon::LexiconWorker> wordWorker;
    bool pendingJapanese{};
    std::shared_ptr<const lexicon::VocabularyIndex> dictionary;
    DictVersion dictionaryVersion;
    QString tokenizerIssue;
    QTimer retry, inferenceTimer;
    std::optional<TurnKey> timedTurn;
    QTimer geometryTimer;
    std::optional<ScheduleRetry> scheduled;
    std::function<bool()> canFinish = []{ return true; };
    bool initialized{}, closing{}, placementRestored{}, settingsRepairRequired{};
    QString themePreview;
    Impl(AppComposition& host, WorkerDispatch work, Clock time, DesktopQuery query,
         lexicon::LexiconAnalyze analyze)
        : app(host), workers(std::move(work)), clock(std::move(time)),
          controller(clock,[this]{
              QMetaObject::invokeMethod(&app,[this]{
                  auto batch=wire ? controller.consumeBatch([this](RunKey run){retireRoute(run);})
                                  : controller.consumeBatch();
                  apply(std::move(batch));
              },Qt::QueuedConnection);
          }), tray(model,[this](SessionInput input){ app.dispatch(std::move(input)); },std::move(query)),
          analyzeWords(std::move(analyze)) {
        tray.setOcr(&ocr);
        QObject::connect(&ocr,&OcrController::changed,&app,[this]{tray.refresh();});
        QObject::connect(&ocr,&OcrController::modeChanged,&app,[this](bool enabled) {
            if (closing) return;
            resumeVoice=!enabled;
            if (enabled) app.dispatch(Visibility{false});
            else resumeAfterOcr();
        });
        QObject::connect(&ocr,&OcrController::returned,&app,[this]{
            if (closing) app.checkFinished();
            else resumeAfterOcr();
        });
        QObject::connect(&ocr,&OcrController::analysisRequested,&app,[this]{pumpLexicon();});
        QObject::connect(&ocr,&OcrController::dialoguePending,&app,[this]{warmUpLexicon();});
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
        QObject::connect(&model, &DesktopViewModel::themePreviewRequested, &app, [this](const QString& theme) {
            themePreview = theme;
            applyTheme(controller.snapshot().display);
        });
        QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, &model, [this] {
            model.refresh(controller.snapshot(), settingsRepairRequired);
        });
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
    void applyTheme(const DisplaySettings& display) const {
        const auto theme = themePreview.isEmpty() ? QString::fromStdString(display.theme) : themePreview;
        const auto scheme = theme == "dark" ? Qt::ColorScheme::Dark :
                            theme == "light" ? Qt::ColorScheme::Light : Qt::ColorScheme::Unknown;
        QGuiApplication::styleHints()->setColorScheme(scheme);
    }
    void resumeAfterOcr() {
        if (resumeVoice && !ocr.ocrMode() && ocr.idle() && !closing) {
            resumeVoice=false;
            app.dispatch(Visibility{true});
        }
    }
    void command(DesktopViewModel::Command cmd) {
        if (closing) return;
        switch (cmd) {
        case DesktopViewModel::Previous: app.dispatch(Navigate{HistoryDirection::Previous}); break;
        case DesktopViewModel::Next: app.dispatch(Navigate{HistoryDirection::Next}); break;
        case DesktopViewModel::Live: app.dispatch(ReturnToLive{}); break;
        case DesktopViewModel::ToggleVisible:
            if (ocr.ocrMode()) ocr.togglePause();
            else app.dispatch(Visibility{!controller.snapshot().visible});
            break;
        case DesktopViewModel::Quit: app.dispatch(Exit{}); break;
        case DesktopViewModel::Retry: app.dispatch(RetryRecognition{}); break;
        case DesktopViewModel::Settings:
            if (!settings) {
                if (!settingsFactory) return;
                app.setSettingsWindow(settingsFactory());
                if (!settings) {
                    tray.reportWorkbenchFailure();
                    return;
                }
            }
            if (settings->windowStates().testFlag(Qt::WindowMinimized))
                settings->setWindowStates(settings->windowStates() & ~Qt::WindowMinimized);
            if (!settings->isVisible()) settings->show();
            settings->raise();
            settings->requestActivate();
            QTimer::singleShot(100, &app, [window = QPointer<QWindow>(settings.get())] {
                if (!window || !window->isVisible()) return;
                const auto hwnd = reinterpret_cast<HWND>(window->winId());
                if (GetForegroundWindow() == hwnd) return;
                FLASHWINFO flash{sizeof(FLASHWINFO), hwnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0};
                FlashWindowEx(&flash);
            });
            break;
        }
    }
    void ensureWordWorker() {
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
    }
    void warmUpLexicon() {
        if (closing || !dictionary || !tokenizerIssue.isEmpty()) return;
        ensureWordWorker();
        wordWorker->warmUp();
    }
    void pumpLexicon() {
        if (closing) return;
        const auto& history = controller.history();
        if (!dictionary || history.dictVersion() != dictionaryVersion || !tokenizerIssue.isEmpty() ||
            (wordWorker && wordWorker->busy())) return;
        if (ocr.ocrMode()) {
            if (ocr.needsAnalysis()) {
                ensureWordWorker();
                ocr.analyzeNext(*wordWorker,dictionaryVersion,dictionary);
            }
            return;
        }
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
        ensureWordWorker();
        wordWorker->analyze(candidate->id, dictionaryVersion, candidate->originalUtf8, dictionary);
    }
    void apply(Effects effects) {
        for (auto& effect : effects) {
            if (auto gap=std::get_if<ReportGap>(&effect)) {
                auto& metrics=controller.inbox().metrics();
                metrics.dropped(gap->reason,gap->sourceSpan);
                metrics.record({Milestone::Gap,{gap->run,0},gap->sourceSpan,-1,0,-1,int(gap->reason)});
            }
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
                ocr.shutdown();
                if (geometryTimer.isActive()) {
                    geometryTimer.stop();
                    emit app.geometryEdited();
                }
                overlay.removeEventFilter(&app);
                overlay.close();
                if (settings) settings->close();
                tray.shutdown();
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
        // Loading the persisted mode may have synchronously resumed voice.
        state=controller.snapshot();
        ocr.setAvailable(ocr.ocrMode() && state.loaded && !state.visible &&
                         state.desktopAvailable && !state.outstandingOwners && !settingsRepairRequired);
        applyTheme(state.display);
        model.refresh(state,settingsRepairRequired);
        if (initialized) {
            overlay.setVisible(state.visible && !ocr.ocrMode() && !waitingMode);
            overlay.trackCaption(state.captions,controller.history(),state.run);
        }
        tray.refresh();
        const bool pending = state.language == "ja" && state.captions.processing && !ocr.ocrMode();
        if (pending && !pendingJapanese) warmUpLexicon();
        pendingJapanese = pending;
        pumpLexicon();
    }
    void shutdownReturned() {
        shutdownComplete=true;
        emit app.shutdownFinished();
    }
    // The GUI receives completion after both the worker and the joiner have returned.
    void joinAway(std::function<void()> work,std::function<void()> complete) {
        auto* thread=QThread::create(std::move(work));
        thread->setParent(&app);
        auto nativeReturn=std::make_shared<resources::ThreadReturn>(*thread);
        QObject::connect(thread,&QThread::finished,&app,[this,thread,nativeReturn,done=std::move(complete)]() mutable {
            nativeReturn->after(&app,[thread,done=std::move(done)]{
                thread->deleteLater();
                done();
            });
        },Qt::QueuedConnection);
        thread->start();
    }
    void joinRetiredRoute() {
        // A capture callback or a queued model acquisition may still pin this binding.
        // After the exchange below no new capture callback can acquire it.
        if(retiring.use_count()!=1) {
            QTimer::singleShot(1,&app,[this]{joinRetiredRoute();});
            return;
        }
        const auto run=retiring->run;
        joinAway([owner=std::move(retiring)]() mutable {owner.reset();},
                 [this,run]{app.dispatch(Released{run,Owner::Route});});
    }
    void retireRoute(RunKey run) {
        if(auto owner=binding.load(); !owner || owner->run!=run) return;
        retiring=binding.exchange({});
        joinRetiredRoute();
    }
    void returnUnused(RunKey run, Owner owner) {
        QMetaObject::invokeMethod(&app,[this,run,owner]{ app.dispatch(Released{run,owner}); },
                                  Qt::QueuedConnection);
    }
    void dispatchNative(const Effect& e) {
        if (capture) capture(e);
        if (auto p = std::get_if<PrepareRoute>(&e)) {
            auto owner = std::make_shared<Binding>();
            owner->run = p->run;
            if (p->route == Route::Local && models) {
                using namespace myasr::resources;
                owner->local = std::make_unique<myasr::local::WhisperWorker>(controller.inbox(),engine);
                binding.store(owner);
                const auto run = p->run;
                models->acquire(run, QString::fromStdString(p->model),
                    [this,run]{return controller.inbox().initiatePreparation(run,[]{});},
                    [this,owner,run,lang=p->language](AcquireResult result) {
                        if (result.status == AcquireStatus::Verified && result.lease) {
                            owner->local->prepare(std::move(result.lease),lang);
                        } else {
                            if (result.status != AcquireStatus::Stale) app.dispatch(Failed{run,WaitReason::Model});
                            retireRoute(run);
                        }
                    });
            } else if (p->route == Route::CloudFile && wire) {
                owner->file = std::make_unique<myasr::cloud::FileTranscriber>(controller.inbox(),*wire,*p,clock);
                binding.store(owner);
            } else if (p->route == Route::CloudRealtime && wire) {
                owner->realtime = std::make_unique<myasr::cloud::RealtimeTranscriber>(controller.inbox(),*wire,*p,clock);
                binding.store(owner);
            } else {
                QMetaObject::invokeMethod(&app,[this,run=p->run,route=p->route] {
                    app.dispatch(Failed{run,route==Route::Local ? WaitReason::Model : WaitReason::Configuration});
                    app.dispatch(Released{run,Owner::Route});
                }, Qt::QueuedConnection);
            }
        } else if (auto p = std::get_if<CancelRun>(&e)) {
            if (auto owner = binding.load(); owner && owner->run == p->run) {
                if (owner->local) owner->local->cancel(p->run);
                if (owner->file) owner->file->cancel(p->run);
                if (owner->realtime) owner->realtime->cancel(p->run);
            }
        } else if (auto p = std::get_if<CutAndDrain>(&e)) {
            if (auto owner = binding.load(); owner && owner->run == p->run) {
                if (owner->file) owner->file->cutAndDrain(*p);
                if (owner->realtime) owner->realtime->cutAndDrain(*p);
            }
        } else if (!capture) {
            if (auto p=std::get_if<PrepareEndpoint>(&e)) returnUnused(p->run,Owner::Endpoint);
        }
    }
    void installNative(net::Transport& transport,CaptureFactory factory,local::EngineFactory decoder) {
        if (workers || capture) return;
        using namespace myasr::audio;
        wire = &transport;
        engine = std::move(decoder);
        auto& inbox = controller.inbox();
        auto vad=QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral(MYASR_VAD_RELATIVE_PATH));
        auto callbacks = segmentationCallbacks(inbox,vad.toStdWString(),
            [this](Segment s){
                controller.inbox().metrics().record({Milestone::Cut,s.turn,s.source});
                if (auto owner=binding.load(); owner && owner->run==s.turn.run) {
                    if (owner->local) owner->local->enqueue(std::move(s));
                    else if (owner->file) owner->file->enqueue(std::move(s));
                }
            }, [this](Audio24 pcm){
                if (auto owner=binding.load(); owner && owner->run==pcm.run && owner->realtime)
                    owner->realtime->enqueue(std::move(pcm));
            }, [this](Cut cut){
                if (auto owner=binding.load(); owner && owner->run==cut.run && owner->realtime)
                    owner->realtime->enqueue(cut);
            }, [this](EndOfInput marker){
                if (auto owner=binding.load(); owner && owner->run==marker.run) {
                    if (owner->local) owner->local->end(marker);
                    else if (owner->file) owner->file->end(marker);
                    else if (owner->realtime) owner->realtime->end(marker);
                }
            });
        if (factory) capture = factory(inbox,std::move(callbacks));
        else {
            auto native = std::make_shared<WasapiCapture>(inbox,std::move(callbacks));
            capture = [native](const Effect& e){ native->dispatch(e); };
        }
    }
};
AppComposition::AppComposition(WorkerDispatch workers,Clock clock,DesktopQuery query,
                               lexicon::LexiconAnalyze analyze) {
    static const bool registered = []{
        initDesktopResources();
        QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/desktop/images/myasr.ico")));
        QQuickStyle::setStyle("FluentWinUI3");
        auto uiFont = QGuiApplication::font();
        uiFont.setFamilies({QStringLiteral("Segoe UI Variable Text"), QStringLiteral("Segoe UI"),
                            QStringLiteral("Microsoft YaHei UI")});
        QGuiApplication::setFont(uiFont);
        qmlRegisterUncreatableType<DesktopViewModel>("MyASR.Desktop",1,0,"Commands","Desktop commands");
        return true;
    }();
    Q_UNUSED(registered);
    QGuiApplication::setQuitOnLastWindowClosed(false);
    impl_ = std::make_unique<Impl>(*this,std::move(workers),std::move(clock),std::move(query),std::move(analyze));
    impl_->model.refresh(snapshot());
    impl_->overlay.installEventFilter(this);
}
bool AppComposition::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Close && watched == impl_->settings.get() && !impl_->closing) {
        // The tray can reopen the same workbench with its current window placement.
        event->ignore();
        impl_->settings->hide();
        return true;
    }
    // Closing just the overlay pauses recognition. Explicit Exit removes this policy.
    if (event->type() == QEvent::Close && watched == &impl_->overlay) {
        event->ignore();
        if (impl_->overlay.isVisible()) dispatch(Visibility{false});
        return true;
    }
    return QObject::eventFilter(watched,event);
}
AppComposition::~AppComposition() {
    if(impl_->wire || impl_->returningCapture || impl_->servicesReturning || (!impl_->workers && impl_->finalCleanup))
        finishBeforeDestruction();
}
void AppComposition::finishBeforeDestruction() {
    if(impl_->shutdownComplete) return;
    if(!impl_->closing) dispatch(Exit{});
    // Routine Exit returns to the outer event loop. An explicit early destructor
    // keeps its own members alive while servicing the same inbox and native fences.
    while(!impl_->shutdownComplete)
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents|QEventLoop::WaitForMoreEvents);
}
bool AppComposition::start(bool loadDefaults) {
    if (impl_->initialized) return true;
    impl_->model.refresh(snapshot(),impl_->settingsRepairRequired);
    impl_->overlay.observeFrames(impl_->controller.inbox().metrics());
    if (!impl_->overlay.initialize()) return false;
    if (snapshot().visible && !impl_->waitingMode) impl_->overlay.show();
    if (!impl_->tray.initialize()) return false;
    impl_->initialized = true;
    if (loadDefaults) dispatch(SettingsLoaded{});
    return true;
}
void AppComposition::deferVoice() {
    impl_->initialVoice=snapshot().visible;
    impl_->waitingMode=true;
    dispatch(Visibility{false});
}
void AppComposition::restoreMode(bool ocr) {
    if (!impl_->waitingMode || impl_->closing) return;
    impl_->waitingMode=false;
    impl_->ocr.restore(ocr);
    if (ocr) {
        dispatch(Visibility{false});
        impl_->command(DesktopViewModel::Settings);
    } else if (impl_->initialVoice) dispatch(Visibility{true});
}
void AppComposition::dispatch(SessionInput input) {
    if (auto* v=std::get_if<Visibility>(&input); v && v->visible &&
        (impl_->waitingMode || impl_->ocr.ocrMode() || impl_->resumeVoice)) return;
    impl_->apply(impl_->controller.dispatch(std::move(input)));
}
QQuickView& AppComposition::overlay() { return impl_->overlay; }
OcrController& AppComposition::ocr() { return impl_->ocr; }
DesktopViewModel& AppComposition::desktop() { return impl_->model; }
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
void AppComposition::installRoutes(myasr::net::Transport& wire,CaptureFactory factory,myasr::local::EngineFactory decoder) {
    impl_->installNative(wire,std::move(factory),std::move(decoder));
}
void AppComposition::setModelStore(myasr::resources::ModelStore* models) {
    using myasr::resources::ModelStore;
    impl_->models=models;
    if(!models) return;
    if (!impl_->workers && !impl_->wire) {
        impl_->defaultWire = net::makeWinHttpTransport();
        installRoutes(*impl_->defaultWire);
    }
    connect(models,&ModelStore::changed,this,&AppComposition::checkFinished);
    connect(models,&ModelStore::published,this,[this](QString id){
        dispatch(ConditionChanged{WaitReason::Model,id.toStdString()});
    });
    auto updateActiveModel=[this,models]{
        const auto state=snapshot();
        models->setActiveModel(state.loaded && state.route==Route::Local ? QString::fromStdString(state.model) : QString{});
    };
    connect(this,&AppComposition::sessionChanged,models,updateActiveModel);
    updateActiveModel();
    connect(this,&AppComposition::exiting,models,&ModelStore::shutdown);
}
void AppComposition::setDictionaryIndex(DictVersion version,
                                       std::shared_ptr<const lexicon::VocabularyIndex> index) {
    if (impl_->closing || !index || version <= impl_->dictionaryVersion) return;
    impl_->dictionaryVersion = version;
    impl_->dictionary = std::move(index);
    impl_->model.setDictionary(version, impl_->dictionary);
    impl_->ocr.dictionaryChanged();
}
QString AppComposition::tokenizerIssue() const { return impl_->tokenizerIssue; }
void AppComposition::setSettingsWindow(std::unique_ptr<QWindow> window) {
    if (window) window->installEventFilter(this);
    impl_->settings = std::move(window);
}
void AppComposition::setSettingsFactory(std::function<std::unique_ptr<QWindow>()> factory) {
    impl_->settings.reset();
    impl_->settingsFactory = std::move(factory);
}
void AppComposition::setFinalCleanup(std::function<void()> cleanup) { impl_->finalCleanup=std::move(cleanup); }
void AppComposition::setCanFinish(std::function<bool()> predicate) { impl_->canFinish = std::move(predicate); }
bool AppComposition::finished() const {
    return impl_->shutdownComplete;
}
void AppComposition::checkFinished() {
    auto& state=*impl_;
    if (!state.closing || state.shutdownComplete || snapshot().outstandingOwners) return;
    const bool settingsDone=state.canFinish();
    const bool modelsDone=!state.models || state.models->finishShutdown();
    const bool wordsDone=!state.wordWorker || state.wordWorker->finishShutdown([this]{checkFinished();});
    if (!state.returningCapture && state.capture) {
        state.returningCapture=true;
        state.joinAway([owner=std::move(state.capture)]() mutable {owner={};},
                       [this]{impl_->captureReturned=true;checkFinished();});
    }
    if(!settingsDone || !modelsDone || !wordsDone || !state.ocr.idle() || (state.returningCapture && !state.captureReturned) ||
       state.servicesReturning) return;
    if(state.finalCleanup || state.defaultWire) {
        state.servicesReturning=true;
        state.joinAway([wire=state.defaultWire.get(),cleanup=std::move(state.finalCleanup)]{
            if(cleanup) cleanup();
            if(wire) wire->shutdown();
        },[this]{impl_->shutdownReturned();});
    } else {
        state.shutdownReturned();
    }
}
