#include "ocr/SentenceGate.h"

#include <algorithm>

namespace myasr::ocr {

SentenceGate::SentenceGate(Clock::duration quietPeriod)
    : quietPeriod_(std::max(quietPeriod, Clock::duration::zero())) {}

void SentenceGate::beginRun() {
    ++run_;
    revision_ = 0;
    submitted_ = 0;
    lastChange_.reset();
    active_ = true;
    hasResult_ = false;
    showContent_ = true;
}

void SentenceGate::stop() {
    active_ = false;
    lastChange_.reset();
    hasResult_ = false;
}

bool SentenceGate::observe(TimePoint time, bool changed) {
    if (!active_ || (lastChange_ && !changed)) return false;
    ++revision_;
    lastChange_ = time;
    hasResult_ = false;
    return true;
}

bool SentenceGate::refresh(TimePoint time) {
    if (!active_ || !lastChange_) return false;
    ++revision_;
    lastChange_ = time - quietPeriod_;
    hasResult_ = false;
    return true;
}

std::optional<SentenceGate::TimePoint> SentenceGate::deadline() const {
    if (!active_ || inFlight_ || !lastChange_ || revision_ == submitted_) return {};
    return *lastChange_ + quietPeriod_;
}

std::optional<SentenceGate::Ticket> SentenceGate::takeReady(TimePoint time) {
    const auto due = deadline();
    if (inFlight_ || !due || time < *due) return {};
    submitted_ = revision_;
    inFlight_ = Ticket{run_, revision_};
    return inFlight_;
}

bool SentenceGate::complete(Ticket ticket, bool success) {
    if (!inFlight_ || *inFlight_ != ticket) return false;
    inFlight_.reset();
    if (!active_ || ticket.run != run_ || ticket.revision != revision_) return false;
    hasResult_ = success;
    return true;
}

void SentenceGate::setShowContent(bool show) { showContent_ = show; }
bool SentenceGate::hasResult() const { return active_ && hasResult_; }
bool SentenceGate::shouldDisplay() const { return showContent_ && hasResult(); }

}
