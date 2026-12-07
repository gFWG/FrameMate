#pragma once

#include "core/CaptionReducer.h"
#include "core/ResultInbox.h"

#include <set>

namespace myasr::core {

struct SessionSnapshot {
    Phase phase = Phase::Paused;
    WaitReason wait = WaitReason::None;
    bool visible = true, desktopAvailable = false, loaded = false, hasCredential = false;
    std::uint64_t revision{}, session{};
    std::optional<std::uint64_t> pendingRevision;
    std::optional<RecognitionTarget> pendingTarget;
    std::optional<SettingsView> saved;
    std::optional<RunKey> run;
    Route route{};
    std::string language, model, endpointName;
    std::size_t outstandingOwners{}, droppedSegments{};
    std::optional<FileSizeIssue> fileSizeIssue;
    CaptionSnapshot captions;
    DisplaySettings display;
};

inline bool canRetryRecognition(const SessionSnapshot& state) {
    return state.phase == Phase::Waiting && !state.run && !state.pendingTarget &&
           state.route != Route::Local && state.hasCredential &&
           (requiresCloudRepair(state.wait) || state.wait == WaitReason::CloudRetryExhausted);
}

// Single UI-thread writer. Workers keep the inbox alive through their final Released.
class SessionController {
public:
    SessionController(Clock clock, std::function<void()> wake);
    SessionController(const SessionController&) = delete;
    SessionController& operator=(const SessionController&) = delete;
    Effects dispatch(SessionInput);
    // Native adapters stop posting work before their threads finish. Their owner
    // asynchronously joins them before dispatching the actual Released receipt.
    Effects consumeBatch(const std::function<void(RunKey)>& retireRoute = {});
    SessionSnapshot snapshot() const;
    const HistoryStore& history() const { return history_; }
    ResultInbox& inbox() { return inbox_; }
private:
    struct Config {
        Route route;
        std::string language, model, key;
        Segmentation segmentation;
        bool operator==(const Config&) const = default;
    };
    Config effective() const;
    void promote(Config);
    void promotePending();
    void reconcile();
    void cancelRetry();
    void retryAt(TimePoint);
    void stop(bool settle);
    void pause();
    void failed(Failed);
    void reportInputLoss(RunKey, const InputLoss&);
    void committed(SettingsCommitted);
    void publishDictionary(DictVersion);
    void clear(ClearCredential);
    void captions(CaptionResult);
    void handle(SessionInput);
    void finishDrain(RunKey);
    void observePhase();
    std::optional<std::tuple<Phase,WaitReason,std::optional<RunKey>>> lastState_;
    Clock clock_;
    ResultInbox inbox_;
    HistoryStore history_;
    CaptionReducer reducer_{history_};
    Effects effects_;
    std::optional<SessionSettings> saved_;
    std::optional<Config> active_, pending_;
    bool visible_ = true, desktop_ = false, sleeping_ = false, masked_ = false;
    std::uint64_t revision_{}, settledRevision_{}, pendingRevision_{}, clearId_{}, session_{}, generation_{}, nextToken_{};
    Phase phase_ = Phase::Paused;
    WaitReason wait_ = WaitReason::None;
    std::optional<RunKey> run_;
    std::set<std::pair<RunKey,Owner>> owners_;
    std::size_t droppedSegments_{};
    std::optional<FileSizeIssue> fileSizeIssue_;
    bool endpointReady_{}, processorReady_{}, routeReady_{};
    std::string endpointName_;
    unsigned cloudFailures_{};
    TimePoint preparedAt_{};
    std::optional<TimePoint> realtimeReadyAt_;
    std::optional<ScheduleRetry> retry_;
    std::optional<TimePoint> cooldown_;
};

}  // namespace myasr::core
