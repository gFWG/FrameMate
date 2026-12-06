#include "core/ResultInbox.h"

#include <algorithm>
#include <type_traits>
#include <utility>

namespace myasr::core {
namespace {
const Draft* queuedDraft(const Delivery& delivery)
{
    auto* caption = std::get_if<CaptionEvent>(&delivery);
    return caption ? std::get_if<Draft>(caption) : nullptr;
}
}

ResultInbox::ResultInbox(Clock clock, std::function<void()> wake)
    : clock_(std::move(clock)), wake_(std::move(wake)) {}

void ResultInbox::measureQueue()
{
    metrics().queue(QueueKind::Results,queue_.size(),queuedBytes_,
                    queue_.empty() ? std::nullopt : std::optional(queue_.front().enqueued));
}
void ResultInbox::append(Delivery event)
{
    size_t bytes=sizeof(Queued);
    if (const auto* caption=std::get_if<CaptionEvent>(&event)) {
        std::visit([&](const auto& e){
            if constexpr(requires {e.completeUtf8;}) bytes+=e.completeUtf8.size();
            if constexpr(requires {e.authoritativeUtf8;}) bytes+=e.authoritativeUtf8.size();
            if constexpr(requires {e.language;}) bytes+=e.language.size();
            if constexpr(requires {e.spans;}) bytes+=e.spans.size()*sizeof(WordSpan);
        },*caption);
    } else if(const auto* input=std::get_if<SessionInput>(&event)) {
        std::visit([&](const auto& e){
            if constexpr(requires {e.inputLoss;}) { if(e.inputLoss) bytes+=e.inputLoss->observed.size()*sizeof(SourceSpan); }
            if constexpr(requires {e.loss;}) bytes+=e.loss.observed.size()*sizeof(SourceSpan);
            if constexpr(requires {e.spans;}) bytes+=e.spans.size()*sizeof(WordSpan);
            if constexpr(requires {e.fieldOrError;}) bytes+=e.fieldOrError.size();
            if constexpr(requires {e.model;}) bytes+=e.model.size();
            if constexpr(requires {e.saved;}) {
                const auto& s=e.saved;
                bytes+=s.language.size()+s.cloudKey.size()+s.localModel.size()+s.fileModel.size()+s.realtimeModel.size();
                if(s.dictionaryPath) bytes+=s.dictionaryPath->size();
                for(const auto& family:s.display.fontFamilies) bytes+=sizeof(std::string)+family.size();
                bytes+=s.display.foreground.size()+s.display.background.size();
                if(s.display.geometry) bytes+=s.display.geometry->screenName.size();
            }
        },*input);
    }
    queuedBytes_+=bytes;
    queue_.push_back({std::move(event),std::chrono::steady_clock::now(),bytes});
    measureQueue();
}
void ResultInbox::enqueue(Delivery event, std::unique_lock<std::mutex>& lock)
{
    append(std::move(event));
    if (!std::exchange(wakePending_, true)) {
        lock.unlock();
        wake_();
    }
}

void ResultInbox::prepare(RunKey run)
{
    std::lock_guard lock(mutex_);
    run_ = run;
    inference_.reset();
    if(inferenceSession_ != run.session) {
        inferenceFailures_=0;
        inferenceSession_=run.session;
    }
    cutoff_.reset();
    deadline_.reset();
    released_ = 0;
    turns_.clear();
    tail_ = Tail::Preparing;
    startClaimed_ = false;
}

void ResultInbox::start(RunKey run)
{
    std::lock_guard lock(mutex_);
    if (run_ == run && tail_ == Tail::Preparing) tail_ = Tail::Capturing;
}

TimePoint ResultInbox::freeze(RunKey run)
{
    std::lock_guard lock(mutex_);
    if (run_ == run && tail_ == Tail::Capturing) {
        deadline_ = clock_() + drainInterval;
        tail_ = Tail::Frozen;
    }
    // A fault may already be ordered in front of the UI's save command.
    return deadline_.value_or(clock_());
}

ResultInbox::RecoveryConditions ResultInbox::revoke(RunKey run)
{
    std::lock_guard lock(mutex_);
    if (run_ != run) return {};
    tail_ = Tail::Closed;
    run_.reset();
    inference_.reset();
    deadline_.reset();
    turns_.clear();
    // Worker/file receipts are independent of transcription result admission.
    eraseQueued([run](const Delivery& d){
        const auto* input = std::get_if<SessionInput>(&d);
        if (!input) return true;
        if (const auto* lost = std::get_if<UnassignedInput>(input)) return lost->run == run;
        const auto* fault = std::get_if<Failed>(input);
        return fault && fault->run == run;
    });
    space_.notify_all();
    return std::exchange(recovery_, {});
}

void ResultInbox::observeRetryAfter(RunKey run, TimePoint due)
{
    std::lock_guard lock(mutex_);
    if (run_ == run) recovery_.retryAfter = std::max(recovery_.retryAfter.value_or(TimePoint::min()), due);
}

void ResultInbox::observeCloudRepair(RunKey run, WaitReason reason)
{
    std::lock_guard lock(mutex_);
    if (run_ == run && requiresCloudRepair(reason)) recovery_.repair = reason;
}

bool ResultInbox::allow(RunKey run, std::unique_lock<std::mutex>& lock, std::optional<TimePoint> retryAfter)
{
    if (run_ != run || tail_ == Tail::Preparing || tail_ == Tail::Closed) return false;
    if (tail_ == Tail::Expired || (deadline_ && clock_() >= *deadline_)) {
        if (retryAfter) recovery_.retryAfter = std::max(recovery_.retryAfter.value_or(TimePoint::min()), *retryAfter);
        if (tail_ != Tail::Expired) {
            tail_ = Tail::Expired;
            enqueue(DrainExpired{run}, lock);
        }
        return false;
    }
    return true;
}

bool ResultInbox::acceptingCapture(RunKey run)
{
    std::lock_guard lock(mutex_);
    return run_ == run && tail_ == Tail::Capturing;
}

bool ResultInbox::readCapture(RunKey run, const std::function<void()>& read)
{
    std::lock_guard lock(mutex_);
    if (run_ != run || tail_ != Tail::Capturing) return false;
    read();
    return true;
}

bool ResultInbox::publishCaptureGap(StreamGap gap)
{
    std::unique_lock lock(mutex_);
    if (run_ != gap.run || tail_ != Tail::Capturing) return false;
    tail_ = Tail::Closed;
    enqueue(CaptionEvent{std::move(gap)}, lock);
    return true;
}

bool ResultInbox::publishCapture(RunKey run, SourcePosition cutoff, const std::function<void()>& enqueuePacket)
{
    std::lock_guard lock(mutex_);
    if (run_ != run || tail_ != Tail::Capturing) return false;
    enqueuePacket();
    cutoff_ = cutoff;
    return true;
}

bool ResultInbox::initiateAudio(RunKey run, const std::function<void()>& initiate)
{
    std::unique_lock lock(mutex_);
    if (!allow(run, lock)) return false;
    initiate();
    return true;
}

bool ResultInbox::captureEnd(RunKey run, const EndPublisher& publishMarker)
{
    std::unique_lock lock(mutex_);
    if (!allow(run, lock) || tail_ != Tail::Frozen) return false;
    publishMarker(cutoff_);
    tail_ = Tail::CaptureEnded;
    return true;
}

bool ResultInbox::endOfInput(RunKey run, const EndPublisher& publishMarker)
{
    std::unique_lock lock(mutex_);
    if (!allow(run, lock) || tail_ != Tail::CaptureEnded) return false;
    publishMarker(cutoff_);
    tail_ = Tail::InputEnded;
    return true;
}

bool ResultInbox::drained(RunKey run)
{
    std::unique_lock lock(mutex_);
    if (!allow(run, lock) || tail_ != Tail::InputEnded || !turns_.empty()) return false;
    tail_ = Tail::Closed;
    enqueue(Drained{run}, lock);
    return true;
}

bool ResultInbox::initiatePreparation(RunKey run, const std::function<void()>& initiate)
{
    std::lock_guard lock(mutex_);
    if (run_ != run || tail_ != Tail::Preparing) return false;
    initiate();
    return true;
}

bool ResultInbox::initiateCaptureStart(RunKey run, const std::function<void()>& initiate)
{
    std::lock_guard lock(mutex_);
    if (run_ != run || tail_ != Tail::Capturing || startClaimed_) return false;
    startClaimed_ = true;
    initiate();
    return true;
}

std::size_t ResultInbox::reservedTerminals() const
{
    if (tail_ == Tail::Expired || tail_ == Tail::Closed) return 0;
    return static_cast<std::size_t>(std::count_if(turns_.begin(), turns_.end(), [](const auto& entry){
        return !entry.second.terminal;
    }));
}

void ResultInbox::checkDeadline(RunKey run)
{
    std::unique_lock lock(mutex_);
    allow(run, lock);
}

void ResultInbox::interrupt(RunKey run, GapReason reason, std::unique_lock<std::mutex>& lock)
{
    tail_ = Tail::Closed;
    enqueue(CaptionEvent{StreamGap{run, {}, reason}}, lock);
}

bool ResultInbox::beginInference(TurnKey turn, SourceSpan source, std::chrono::nanoseconds audioDuration)
{
    std::unique_lock lock(mutex_);
    if (!allow(turn.run,lock) || inference_) return false;
    const auto row=turns_.find(turn.seq);
    if (row==turns_.end() || row->second.terminal) return false;
    if (queue_.size()+reservedTerminals()>=eventLimit) {
        interrupt(turn.run,GapReason::CapacityExceeded,lock);
        return false;
    }
    const auto started=clock_();
    const auto budget = std::max(std::chrono::nanoseconds(std::chrono::seconds(15)), 3 * audioDuration);
    InferenceStarted timing{turn,started,started+std::chrono::ceil<TimePoint::duration>(budget)};
    inference_=Inference{timing,source};
    metrics().record({Milestone::Inference,turn,source});
    enqueue(timing,lock);
    return true;
}

void ResultInbox::failInference(GapReason gap, WaitReason reason, std::unique_lock<std::mutex>& lock)
{
    const auto turn=inference_->timing.turn;
    // Settle the turn before the reserved run fault, in one admission decision.
    append(CaptionEvent{Gap{turn,inference_->source,gap}});
    inference_.reset();
    tail_=Tail::Closed;
    enqueue(SessionInput{Failed{turn.run,reason}},lock);
}

bool ResultInbox::expireInference(std::unique_lock<std::mutex>& lock)
{
    if (clock_() < inference_->timing.deadline) return false;
    const auto reason = ++inferenceFailures_ >= 3 ? WaitReason::Model : WaitReason::Stream;
    failInference(GapReason::Timeout, reason, lock);
    return true;
}

void ResultInbox::checkInferenceDeadline(TurnKey turn)
{
    std::unique_lock lock(mutex_);
    if (inference_ && inference_->timing.turn == turn && allow(turn.run,lock))
        expireInference(lock);
}

bool ResultInbox::publish(CaptionEvent event)
{
    // Annotations are independent of run lifetime. Use the reliable worker lane.
    if (auto* annotation = std::get_if<Annotated>(&event)) {
        post(std::move(*annotation));
        return true;
    }
    const TurnKey key = std::visit([](const auto& e) -> TurnKey {
        if constexpr (requires { e.turn; }) return e.turn;
        else if constexpr (requires { e.run; }) return {e.run,0};
        else return {};
    }, event);
    std::unique_lock lock(mutex_);
    if (!allow(key.run,lock)) return false;
    if (inference_ && inference_->timing.turn == key &&
        (std::holds_alternative<Final>(event) || std::holds_alternative<Gap>(event))) {
        if (expireInference(lock)) return false;
        if (auto gap=std::get_if<Gap>(&event)) {
            if (++inferenceFailures_>=3) {
                failInference(gap->reason,WaitReason::Model,lock);
                return false;
            }
        } else inferenceFailures_=0;
        inference_.reset();
    }
    if (std::holds_alternative<StreamGap>(event)) {
        tail_ = Tail::Closed;
        enqueue(std::move(event), lock);
        return true;
    }
    if (key.seq && key.seq <= released_) return true;

    auto it = turns_.find(key.seq);
    if (std::holds_alternative<Open>(event) && it == turns_.end()) {
        if (turns_.size() >= maxPendingCaptionTurns) {
            interrupt(key.run, GapReason::CapacityExceeded, lock);
            return false;
        }
        it = turns_.try_emplace(key.seq).first;
    }
    auto sameDraft = [&](const Delivery& d){
        const auto* draft = queuedDraft(d);
        return draft && draft->turn == key;
    };
    bool terminal = std::holds_alternative<Final>(event) || std::holds_alternative<Gap>(event);
    if (it != turns_.end()) {
        auto& row = it->second;
        if (auto* draft = std::get_if<Draft>(&event)) {
            if (row.terminal || row.draftsFrozen || (row.revision && draft->revision <= *row.revision)) return true;

            if (draft->completeUtf8.size() > maxCaptionTextBytes) {
                row.draftsFrozen = true;
                return true;
            }
            if (!validCaptionUtf8(draft->completeUtf8)) return true;
            row.revision = draft->revision;
            // Append at the new publication position, never move a revision before a file receipt.
            eraseQueued(sameDraft);
        } else if (terminal) {
            eraseQueued(sameDraft);
            row.terminal = true;
        }
    }
    if (queue_.size() + reservedTerminals() >= eventLimit) {
        interrupt(key.run, GapReason::CapacityExceeded, lock);
        return false;
    }
    // Oversized finals need only their size class and provenance in the reducer.
    if (auto* final = std::get_if<Final>(&event); final && final->authoritativeUtf8.size() > maxCaptionTextBytes) {
        final->authoritativeUtf8 = std::string(maxCaptionTextBytes + 1, ' ');
    }
    while (!turns_.empty() && turns_.begin()->first == released_ + 1 && turns_.begin()->second.terminal) {
        ++released_;
        turns_.erase(turns_.begin());
    }
    enqueue(std::move(event), lock);
    return true;
}

void ResultInbox::post(SessionInput event)
{
    std::unique_lock lock(mutex_);
    if (auto* ready = std::get_if<RouteReady>(&event); ready && !ready->received) ready->received = clock_();
    if (auto* fault = std::get_if<Failed>(&event)) {
        if (!fault->received) fault->received = clock_();
        if (run_ != fault->run || tail_ == Tail::Closed) return;
        if (requiresCloudRepair(fault->reason)) recovery_.repair = fault->reason;
        // A fault has its own FIFO slot, even when ordinary notifications are blocked.
        // A drain deadline reached first settles through the earlier absolute cutoff.
        if (tail_ != Tail::Preparing && !allow(fault->run, lock, fault->retryAfter)) return;
        tail_ = Tail::Closed;
        enqueue(std::move(event), lock);
        return;
    }
    space_.wait(lock, [&]{ return queue_.size() + reservedTerminals() < eventLimit; });
    if (const auto* lost = std::get_if<UnassignedInput>(&event); lost && !allow(lost->run, lock)) return;
    enqueue(std::move(event), lock);
}

std::vector<Delivery> ResultInbox::takeBatch()
{
    std::vector<Delivery> result;
    std::unique_lock lock(mutex_);
    while (result.size() < batchLimit && !queue_.empty()) {

        queuedBytes_-=queue_.front().bytes;
        result.push_back(std::move(queue_.front()));
        queue_.pop_front();
    }
    measureQueue();
    const bool more = !queue_.empty();
    wakePending_ = more;
    lock.unlock();
    space_.notify_all();
    if (more) wake_();
    return result;
}
}  // namespace myasr::core
