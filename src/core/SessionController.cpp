#include "core/SessionController.h"

#include <algorithm>
#include <utility>
#include <random>

namespace myasr::core {
namespace {
template<class... Handlers> struct Overload : Handlers... { using Handlers::operator()...; };
constexpr unsigned maxCloudRetries = 6;
std::chrono::milliseconds cloudBackoff(unsigned failures)
{
    const auto ceiling = std::min(30u, 1u << failures);
    static thread_local std::minstd_rand random(std::random_device{}());
    const auto ms = std::uniform_int_distribution<unsigned>(800 * ceiling, 1000 * ceiling)(random);
    return std::chrono::milliseconds(ms);
}
bool automaticRetry(WaitReason reason)
{
    return reason == WaitReason::Network || reason == WaitReason::Endpoint || reason == WaitReason::Stream;
}
bool manualCloudRetry(WaitReason reason)
{
    return requiresCloudRepair(reason) || reason == WaitReason::CloudRetryExhausted;
}
}

SessionController::SessionController(Clock clock, std::function<void()> wake)
    : clock_(std::move(clock)), inbox_(clock_, std::move(wake)) {}

SessionController::Config SessionController::effective() const
{
    const auto& s = *saved_;
    const auto& model = s.route == Route::Local ? s.localModel :
                        s.route == Route::CloudFile ? s.fileModel : s.realtimeModel;
    const auto& segmentation = s.route == Route::Local ? s.localSegmentation :
                               s.route == Route::CloudFile ? s.cloudFileSegmentation : s.cloudRealtimeSegmentation;
    return {s.route, s.language, model, s.route == Route::Local || masked_ ? std::string{} : s.cloudKey,
            {segmentation.vadEnabled, segmentation.vadEnabled ? segmentation.endSilenceMs : segmentation.fixedWindowMs}};
}

void SessionController::cancelRetry()
{
    if (retry_) {
        effects_.push_back(CancelRetry{retry_->token});
        retry_.reset();
    }
}

void SessionController::retryAt(TimePoint due)
{
    if (retry_ && retry_->session == session_ && retry_->due == due) return;
    cancelRetry();
    retry_ = ScheduleRetry{session_, ++nextToken_, due};
    effects_.push_back(*retry_);
}

void SessionController::promote(Config target)
{
    cancelRetry();
    active_ = std::move(target);
    cloudFailures_ = 0;
    droppedSegments_ = 0;
    ++session_;
    wait_ = WaitReason::None;
}

void SessionController::promotePending()
{
    if (!pending_) return;
    promote(std::move(*pending_));
    pending_.reset();
}

void SessionController::reconcile()
{
    if (phase_ == Phase::Exiting) return;
    if (!visible_ || !desktop_ || sleeping_) {
        phase_ = Phase::Paused;
        return;
    }
    if (run_) {
        if (phase_ == Phase::Preparing && endpointReady_ && processorReady_ && routeReady_) {
            phase_ = Phase::Starting;
            inbox_.start(*run_);
            reducer_.beginRun(*run_);
            effects_.push_back(StartCapture{*run_});
        }
        return;
    }
    phase_ = Phase::Waiting;
    if (!active_) { wait_ = WaitReason::Settings; return; }
    if (active_->route != Route::Local && active_->key.empty()) {
        wait_ = WaitReason::Credentials;
        return;
    }
    if (wait_ != WaitReason::None && wait_ != WaitReason::Releases) return;
    if (!owners_.empty()) { wait_ = WaitReason::Releases; return; }
    if (active_->route != Route::Local && cooldown_ && clock_() < *cooldown_) {
        wait_ = WaitReason::Network;
        retryAt(*cooldown_);
        return;
    }
    wait_ = WaitReason::None;
    run_ = RunKey{session_, ++generation_};
    endpointReady_ = processorReady_ = routeReady_ = false;
    realtimeReadyAt_.reset();
    phase_ = Phase::Preparing;
    fileSizeIssue_.reset();
    inbox_.prepare(*run_);
    preparedAt_=clock_();
    inbox_.metrics().record({Milestone::Prepare,{*run_,0}});
    owners_.insert({*run_,Owner::Endpoint});
    owners_.insert({*run_,Owner::Route});
    effects_.push_back(PrepareEndpoint{*run_});
    effects_.push_back(PrepareRoute{*run_,active_->route,active_->model,active_->language,active_->key});
}

void SessionController::captions(CaptionResult result)
{
    if (!result.annotationCandidates.empty())
        effects_.push_back(AnnotateEntries{std::move(result.annotationCandidates)});
    if (!run_) return;
    if (result.gapReason) {
        // A turn that settled without a caption is visible loss, regardless of its cause.
        // Stream faults have their own waiting state; intentional cancellation is silent.
        if (result.status == CaptionStatus::Accepted && *result.gapReason != GapReason::Cancelled)
            ++droppedSegments_;
        fileSizeIssue_ = result.fileSize;
        effects_.push_back(ReportGap{*run_, *result.gapReason, result.fileSize, result.sourceSpan});
    }
    if (result.status == CaptionStatus::Overflow || result.status == CaptionStatus::ProtocolError ||
        result.status == CaptionStatus::StreamInterrupted) failed({*run_,WaitReason::Stream});
}

void SessionController::stop(bool settle)
{
    if (!run_) return;
    const auto run = *run_;
    const auto conditions = inbox_.revoke(run);
    if (active_->route != Route::Local) {
        if (conditions.retryAfter) cooldown_ = std::max(cooldown_.value_or(TimePoint::min()), *conditions.retryAfter);
        if (conditions.repair != WaitReason::None) wait_ = conditions.repair;
    }
    if (settle) captions(reducer_.settleRun(run));
    reducer_.retireRun(run);
    effects_.push_back(CancelRun{run});
    run_.reset();
    endpointName_.clear();
}

void SessionController::pause()
{
    cancelRetry();
    stop(false);
    droppedSegments_ = 0;
    promotePending();
    if (!active_ || active_->route == Route::Local || !manualCloudRetry(wait_)) wait_ = WaitReason::None;
    phase_ = Phase::Paused;
}

void SessionController::finishDrain(RunKey run)
{
    if (run_ != run || phase_ != Phase::Draining) return;
    stop(true);
    promotePending();
    reconcile();
}

void SessionController::reportInputLoss(RunKey run, const InputLoss& loss)
{
    if (run != run_) return;
    // Unassigned audio has no turn ID. Its spans are the disjoint, observed losses.
    droppedSegments_ += loss.observed.size();
    if (loss.observed.empty()) effects_.push_back(ReportGap{run, loss.reason});
    for (const auto& span : loss.observed)
        effects_.push_back(ReportGap{run, loss.reason, {}, span});
}

void SessionController::failed(Failed event)
{
    if (event.run != run_) return;
    if (event.inputLoss) reportInputLoss(event.run, *event.inputLoss);
    if (event.retryAfter && active_->route != Route::Local)
        cooldown_ = std::max(cooldown_.value_or(TimePoint::min()), *event.retryAfter);
    if (phase_ == Phase::Draining) {
        finishDrain(event.run);
        return;
    }
    // A definitive cloud response can already be observed while a different owner's fault is delivered.
    wait_ = event.reason;
    stop(true);
    phase_ = Phase::Waiting;
    if (automaticRetry(wait_)) {
        auto delay = std::chrono::milliseconds(1000);
        if (active_->route != Route::Local && (wait_ == WaitReason::Network || wait_ == WaitReason::Stream)) {
            if (realtimeReadyAt_ && event.received.value_or(clock_()) - *realtimeReadyAt_ >= std::chrono::seconds(30))
                cloudFailures_ = 0;
            if (cloudFailures_ == maxCloudRetries) {
                wait_ = WaitReason::CloudRetryExhausted;
                return;
            }
            delay = cloudBackoff(cloudFailures_++);
        }
        const auto due = clock_() + delay;
        if (active_->route == Route::Local) retryAt(event.retryAfter.value_or(due));
        else retryAt(std::max(due, cooldown_.value_or(TimePoint::min())));
    }
}

void SessionController::publishDictionary(DictVersion version)
{
    if (!history_.setDictVersion(version)) return;
    std::vector<HistoryId> ids;
    for (const auto& entry : history_.entries())
        if (entry.language == "ja") ids.push_back(entry.id);
    if (!ids.empty()) effects_.push_back(AnnotateEntries{std::move(ids)});
}

void SessionController::committed(SettingsCommitted event)
{
    if (event.revision <= revision_ || !saved_) return;
    revision_ = event.revision;
    if (event.keyEdit == KeyEdit::Set && event.id > clearId_) masked_ = false;
    saved_ = std::move(event.saved);
    history_.setLimit(saved_->display.historyLimit);
    if (event.dictionary) publishDictionary(*event.dictionary);
    auto target = effective();
    if (pending_) {
        if (target != *pending_) {
            pending_ = std::move(target);
            pendingRevision_ = revision_;
        }
        return;
    }
    if (target != *active_) {
        if (phase_ == Phase::Starting || phase_ == Phase::Running) {
            const auto deadline = inbox_.freeze(*run_);
            pending_ = std::move(target);
            pendingRevision_ = revision_;
            phase_ = Phase::Draining;
            effects_.push_back(CutAndDrain{*run_,deadline});
            return;
        }
        stop(false);
        promote(std::move(target));
    } else if (event.explicitSave && (phase_ == Phase::Waiting || phase_ == Phase::Paused) &&
               manualCloudRetry(wait_) &&
               active_->route != Route::Local && !active_->key.empty()) {
        wait_ = WaitReason::None;
        cloudFailures_ = 0;
    }
    reconcile();
}

void SessionController::clear(ClearCredential event)
{
    if (event.id <= clearId_) return;
    clearId_ = event.id;
    masked_ = true;
    if (pending_) pending_->key.clear();
    if (!active_ || active_->route == Route::Local) return;
    cancelRetry();
    stop(false);
    if (pending_) promotePending();
    else {
        auto config = *active_;
        config.key.clear();
        promote(std::move(config));
    }
    reconcile();
}

void SessionController::handle(SessionInput input)
{
    if (auto* release = std::get_if<Released>(&input)) {
        owners_.erase({release->run,release->owner});
        reconcile();
        return;
    }
    if (auto* receipt = std::get_if<SettingsCommitted>(&input)) {
        if (receipt->revision <= settledRevision_) return;
        settledRevision_ = receipt->revision;
        effects_.push_back(SaveSettled{receipt->id,receipt->revision});
    }
    if (auto* error = std::get_if<SettingsFailed>(&input)) {
        effects_.push_back(SaveError{error->id,std::move(error->fieldOrError),clearId_ != 0 && error->id == clearId_});
        return;
    }
    if (phase_ == Phase::Exiting) return;
    std::visit(Overload{
        [&](SettingsLoaded e){
            if (saved_) return;
            saved_ = std::move(e.saved);
            history_.setLimit(saved_->display.historyLimit);
            promote(effective());
            reconcile();
        },
        [&](SettingsCommitted e){ committed(std::move(e)); },
        [&](ClearCredential e){ clear(e); },
        [&](Visibility e){
            if (!visible_ && e.visible && active_ && active_->route != Route::Local && requiresCloudRepair(wait_)) {
                wait_ = WaitReason::None;
                cloudFailures_ = 0;
            }
            visible_ = e.visible;
            if (!visible_) pause(); else reconcile();
        },
        [&](DesktopAvailable e){
            desktop_ = e.available && !sleeping_;
            if (!desktop_) pause(); else reconcile();
        },
        [&](Sleep){ sleeping_ = true; desktop_ = false; pause(); },
        [&](Resume){ sleeping_ = false; desktop_ = false; pause(); effects_.push_back(CheckDesktop{}); },
        [&](Exit){ cancelRetry(); stop(false); pending_.reset(); visible_ = false; phase_ = Phase::Exiting; },
        [&](EndpointReady e){
            if (phase_ != Phase::Preparing || run_ != e.run || endpointReady_) return;
            endpointReady_ = true;
            endpointName_ = std::move(e.friendlyName);
            owners_.insert({e.run,Owner::Processor});
            effects_.push_back(PrepareProcessor{e.run,e.format,active_->segmentation,active_->route,active_->language});
            reconcile();
        },
        [&](ProcessorReady e){
            if (phase_ != Phase::Preparing || run_ != e.run || !endpointReady_) return;
            processorReady_ = true;
            reconcile();
        },
        [&](RouteReady e){
            if (phase_ != Phase::Preparing || run_ != e.run) return;
            if (active_->route == Route::CloudRealtime && !routeReady_) realtimeReadyAt_ = e.received.value_or(clock_());
            if (!routeReady_) inbox_.metrics().record({Milestone::Ready,{e.run,0},{},
                std::chrono::duration_cast<std::chrono::microseconds>(e.received.value_or(clock_())-preparedAt_).count()});
            routeReady_ = true;
            reconcile();
        },
        [&](Started e){ if (phase_ == Phase::Starting && run_ == e.run) phase_ = Phase::Running; },
        [&](Failed e){ failed(std::move(e)); },
        [&](const UnassignedInput& e){ reportInputLoss(e.run, e.loss); },
        [&](RetryDue e){
            if (!retry_ || retry_->session != e.session || retry_->token != e.token ||
                phase_ != Phase::Waiting || clock_() < retry_->due) return;
            retry_.reset();
            wait_ = WaitReason::None;
            reconcile();
        },
        [&](ConditionChanged e){
            if (!active_ || phase_ != Phase::Waiting || wait_ != e.reason) return;
            if (!automaticRetry(e.reason) && e.reason != WaitReason::Model) return;
            if (e.reason == WaitReason::Model && active_->model != e.model) return;
            cancelRetry();
            wait_ = WaitReason::None;
            reconcile();
        },
        [&](Navigate e){ history_.navigate(e.direction); },
        [&](SelectHistory e){ history_.select(e.id); },
        [&](ReturnToLive){ history_.returnToLive(); },
        [&](Annotated e){ history_.attach(std::move(e)); },
        [&](DictionaryPublished e){ publishDictionary(e.version); },
        [](SettingsFailed){}, [](Released){}
    },std::move(input));
}

void SessionController::observePhase()
{
    auto state=std::tuple{phase_,wait_,run_};
    if(lastState_==state) return;
    inbox_.metrics().record({Milestone::State,{run_.value_or(RunKey{session_,0}),0},{},-1,0,int(phase_),int(wait_)});
    lastState_=state;
}

Effects SessionController::dispatch(SessionInput input)
{
    handle(std::move(input));
    observePhase();
    return std::exchange(effects_, {});
}

Effects SessionController::consumeBatch(const std::function<void(RunKey)>& retireRoute)
{
    for (auto& delivery : inbox_.takeBatch()) {
        std::visit(Overload{
            [&](SessionInput e){
                const auto* stopped=std::get_if<Released>(&e);
                if (stopped && stopped->owner==Owner::Route && retireRoute) retireRoute(stopped->run);
                else handle(std::move(e));
            },
            [&](CaptionEvent e){
                if (!run_) return;
                const auto* final = std::get_if<Final>(&e);
                const bool fileFinal = active_->route == Route::CloudFile && final && final->turn.run == *run_;
                const auto measured = final ? std::optional(Measurement{Milestone::Final,final->turn,final->sourceSpan}) : std::nullopt;
                auto result = reducer_.accept(std::move(e));
                if (measured && result.status == CaptionStatus::Accepted && !result.gapReason)
                    inbox_.metrics().record(*measured);
                if (fileFinal && result.status == CaptionStatus::Accepted && !result.gapReason) {
                    cloudFailures_ = 0;
                    fileSizeIssue_.reset();
                }
                captions(std::move(result));
            },
            [&](InferenceStarted start){ if (run_==start.turn.run) effects_.push_back(start); },
            [&](auto marker){ finishDrain(marker.run); }
        },std::move(delivery));
        observePhase();
    }
    return std::exchange(effects_, {});
}

SessionSnapshot SessionController::snapshot() const
{
    SessionSnapshot view;
    view.phase = phase_;
    view.wait = wait_;
    view.visible = visible_;
    view.desktopAvailable = desktop_;
    view.loaded = saved_.has_value();
    view.hasCredential = saved_ && !masked_ && !saved_->cloudKey.empty();
    view.revision = revision_;
    view.session = session_;
    if (pending_) {
        view.pendingRevision = pendingRevision_;
        view.pendingTarget = RecognitionTarget{pending_->route,pending_->language,pending_->model};
    }
    if (saved_) view.saved = static_cast<const SettingsView&>(*saved_);
    view.run = run_;
    view.endpointName = endpointName_;
    if (active_) {
        view.route = active_->route;
        view.language = active_->language;
        view.model = active_->model;
    }
    view.outstandingOwners = owners_.size();
    view.fileSizeIssue = fileSizeIssue_;
    view.droppedSegments = droppedSegments_;
    view.captions = reducer_.snapshot();
    if (saved_) view.display = saved_->display;
    return view;
}
}  // namespace myasr::core
