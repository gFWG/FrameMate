#include "ocr/SentenceGate.h"

#include <algorithm>

namespace myasr::ocr {

void SentenceGate::beginRun() {
    stop();
    ++run_;
    active_ = true;
}

void SentenceGate::stop() {
    active_ = false;
    steady_ = false;
    lastChange_.reset();
    lastSubmit_.reset();
    due_.reset();
    followUp_.reset();
    // An outstanding native call still owns the worker until complete().
}

void SentenceGate::observe(TimePoint time, bool changed, bool steady) {
    if (!active_ || (lastChange_ && !changed)) return;
    setSteady(steady, time);
    const auto interval = steady_ ? steadyInterval : probeInterval;
    if (!due_ || time < *due_) {
        if (!lastChange_ || time - *lastChange_ >= interval) {
            limit_ = time + interval;
        } else if (lastSubmit_) {
            limit_ = std::max(*lastSubmit_ + interval, time);
        }
        if (steady_ && lastSubmit_) {
            const auto target = std::max(time + launchDelay, *lastSubmit_ + interval);
            // Keep the first scheduled steady probe as background motion continues.
            due_ = due_ ? std::min(*due_, target) : target;
        } else {
            due_ = std::min(time + launchDelay, limit_);
        }
    }
    lastChange_ = time;
}

void SentenceGate::setSteady(bool steady, TimePoint time) {
    if (!active_ || steady_ == steady) return;
    steady_ = steady;
    const auto interval = steady_ ? steadyInterval : probeInterval;
    if (!due_ || *due_ <= time) return;
    limit_ = lastSubmit_ ? std::max(*lastSubmit_ + interval, time) : time + interval;
    const auto target = lastChange_.value_or(time) + launchDelay;
    due_ = steady_ && lastSubmit_ ? std::max(target, limit_)
                                  : std::max(time, std::min(target, limit_));
}

void SentenceGate::onDialogueCleared(TimePoint time) {
    if (!active_) return;
    steady_ = false;
    lastSubmit_.reset();
    limit_ = time + probeInterval;
    if (due_) due_ = std::min(*due_, time + launchDelay);
}

void SentenceGate::requestFollowUp(TimePoint time, std::chrono::milliseconds delay) {
    if (!active_) return;
    // Background observations can debounce their own deadline independently.
    const auto target = time + delay;
    followUp_ = followUp_ ? std::min(*followUp_, target) : target;
}

bool SentenceGate::refresh(TimePoint time) {
    if (!active_ || !lastChange_) return false;
    ++run_;
    due_ = time;
    followUp_.reset();
    lastSubmit_.reset();
    return true;
}

void SentenceGate::confirm() {
    if (active_ && !nextDue()) followUp_ = limit_;
}

std::optional<SentenceGate::TimePoint> SentenceGate::nextDue() const {
    if (!due_) return followUp_;
    if (!followUp_) return due_;
    return std::min(*due_, *followUp_);
}

std::optional<SentenceGate::TimePoint> SentenceGate::deadline() const {
    return inFlight_ ? std::nullopt : nextDue();
}

std::optional<SentenceGate::Ticket> SentenceGate::takeReady(TimePoint time) {
    const auto ready = deadline();
    if (!ready || time < *ready) return {};
    due_.reset();
    followUp_.reset();
    lastSubmit_ = time;
    limit_ = time + (steady_ ? steadyInterval : probeInterval);
    inFlight_ = Ticket{run_, ++revision_, time, lastChange_.value_or(time)};
    return inFlight_;
}

bool SentenceGate::complete(Ticket ticket) {
    if (!inFlight_ || *inFlight_ != ticket) return false;
    inFlight_.reset();
    return active_ && ticket.run == run_;
}

}
