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
    lastChange_.reset();
    due_.reset();
    // An outstanding native call still owns the worker until complete().
}

void SentenceGate::observe(TimePoint time, bool changed) {
    if (!active_ || (lastChange_ && !changed)) return;
    // Never push an already due request back, including a queued manual refresh.
    if (!due_ || time < *due_) {
        if (!lastChange_ || time - *lastChange_ >= quiet) limit_ = time + interval;
        due_ = std::min(time + quiet, limit_);
    }
    lastChange_ = time;
}

bool SentenceGate::refresh(TimePoint time) {
    if (!active_ || !lastChange_) return false;
    ++run_;
    due_ = time;
    return true;
}

void SentenceGate::confirm() {
    // A small text edit needs one more sample even if capture goes silent.
    if (active_ && !due_) due_ = limit_;
}

std::optional<SentenceGate::TimePoint> SentenceGate::deadline() const {
    return inFlight_ ? std::nullopt : due_;
}

std::optional<SentenceGate::Ticket> SentenceGate::takeReady(TimePoint time) {
    if (inFlight_ || !due_ || time < *due_) return {};
    due_.reset();
    limit_ = time + interval;
    inFlight_ = Ticket{run_, ++revision_};
    return inFlight_;
}

bool SentenceGate::complete(Ticket ticket) {
    if (!inFlight_ || *inFlight_ != ticket) return false;
    inFlight_.reset();
    return active_ && ticket.run == run_;
}

}
