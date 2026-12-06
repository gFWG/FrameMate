#pragma once

#include "core/Metrics.h"

#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>

namespace myasr::core {

struct Drained { RunKey run; };
struct DrainExpired { RunKey run; };
using Delivery = std::variant<CaptionEvent, Drained, DrainExpired, InferenceStarted, SessionInput>;

// Shared by producers and the single UI consumer. Except for capture start,
// admission callbacks run under the lock and must not block or re-enter this object.
class ResultInbox {
public:
    static constexpr std::size_t eventLimit = 256, batchLimit = 32;
    ResultInbox(Clock clock, std::function<void()> wake);
    // Install before starting any producer. The sink outlives this inbox.
    void setMetrics(Metrics& sink) { metrics_ = &sink; }
    Metrics& metrics() const { return *metrics_; }
    // Capture-only lanes close at freeze. A successful check claims one driver
    // operation; revoke may occur while it runs. Only publishCapture commits data.
    // Already-admitted DSP data uses initiateAudio.
    bool acceptingCapture(RunKey);
    bool publishCaptureGap(StreamGap);
    bool publishCapture(RunKey, SourcePosition cutoff, const std::function<void()>& enqueue);
    bool initiatePreparation(RunKey, const std::function<void()>& initiate);
    // Claim once under the lock, then invoke the driver start outside it. Revoke can
    // win after the claim; the caller must retain ownership until the call returns
    // and stop/release the endpoint if capture is no longer accepted.
    bool initiateCaptureStart(RunKey, const std::function<void()>& initiate);
    bool initiateAudio(RunKey, const std::function<void()>& initiate);
    bool beginInference(TurnKey, SourceSpan, std::chrono::nanoseconds audioDuration);
    void checkInferenceDeadline(TurnKey);
    bool publish(CaptionEvent);
    using EndPublisher = std::function<void(std::optional<SourcePosition>)>;
    bool captureEnd(RunKey, const EndPublisher&);
    bool endOfInput(RunKey, const EndPublisher&);
    bool drained(RunKey);
    void checkDeadline(RunKey);
    // Remember a server cooldown as soon as its response headers have arrived.
    void observeRetryAfter(RunKey, TimePoint);
    void observeCloudRepair(RunKey, WaitReason);
    // Reliable worker notifications, including file receipts. Worker threads only:
    // ordinary receipts wait for capacity. Active failures close admission in a reserved
    // FIFO slot. Keep pumping until owners exit and all releases have been delivered.
    void post(SessionInput);

private:
    friend class SessionController;
    void prepare(RunKey);
    void start(RunKey);
    TimePoint freeze(RunKey);
    struct RecoveryConditions {
        std::optional<TimePoint> retryAfter;
        WaitReason repair = WaitReason::None;
    };
    RecoveryConditions revoke(RunKey);
    std::vector<Delivery> takeBatch();
    void enqueue(Delivery, std::unique_lock<std::mutex>&);
    bool allow(RunKey, std::unique_lock<std::mutex>&, std::optional<TimePoint> retryAfter = {});
    void interrupt(RunKey, GapReason, std::unique_lock<std::mutex>&);
    Metrics silent_;
    Metrics* metrics_ = &silent_;
    Clock clock_;
    std::function<void()> wake_;
    std::mutex mutex_;
    std::condition_variable space_;
    struct Queued : Delivery {
        TimePoint enqueued;
        size_t bytes;
    };
    std::deque<Queued> queue_;
    size_t queuedBytes_{};
    void append(Delivery);
    void measureQueue();
    template<class Predicate> void eraseQueued(Predicate predicate) {
        std::erase_if(queue_, [&](const Queued& row){
            if (!predicate(row)) return false;
            queuedBytes_ -= row.bytes;
            return true;
        });
        measureQueue();
    }
    std::size_t reservedTerminals() const;
    struct Inference { InferenceStarted timing; SourceSpan source; };
    std::optional<Inference> inference_;
    unsigned inferenceFailures_{};
    std::optional<uint64_t> inferenceSession_;
    bool expireInference(std::unique_lock<std::mutex>&);
    void failInference(GapReason, WaitReason, std::unique_lock<std::mutex>&);
    bool startClaimed_{};
    bool wakePending_{};
    std::optional<RunKey> run_;
    std::optional<TimePoint> deadline_;
    std::optional<SourcePosition> cutoff_;
    // Metadata stays with the generation even if the UI already took its expiry marker.
    RecoveryConditions recovery_;
    enum class Tail { Preparing, Capturing, Frozen, CaptureEnded, InputEnded, Expired, Closed };
    Tail tail_ = Tail::Closed;
    struct TurnAdmission { bool terminal{}, draftsFrozen{}; std::optional<std::uint64_t> revision; };
    std::map<std::uint64_t, TurnAdmission> turns_;
    std::uint64_t released_{};
};

}  // namespace myasr::core
