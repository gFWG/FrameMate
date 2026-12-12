#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

namespace myasr::ocr {

// A single-threaded scheduling policy. The caller owns image data and must
// serialize capture observations, timer ticks and worker completions.
class SentenceGate {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    struct Ticket {
        std::uint64_t run{};
        std::uint64_t revision{};
        friend bool operator==(const Ticket&, const Ticket&) = default;
    };

    explicit SentenceGate(Clock::duration quietPeriod = std::chrono::milliseconds(250));

    // Running calls are not cancelled by stop or beginRun. Their completion
    // still releases the single worker slot, but cannot publish old results.
    void beginRun();
    void stop();

    // changed must describe detected text changes, not generic background
    // animation. The first frame always starts a revision. Returns true when
    // the caller must clear its previously displayed sentence.
    bool observe(TimePoint time, bool changed);

    // Request immediate recognition of the latest observed frame. A running
    // inference completes first and its older result will be discarded.
    bool refresh(TimePoint time);

    // No deadline is exposed while the worker is busy. After a completion,
    // schedule the returned deadline even if no further frames arrive.
    std::optional<TimePoint> deadline() const;
    std::optional<Ticket> takeReady(TimePoint time);

    // Returns true when this was the current task for the current revision.
    // success=false settles a rejected/failed sentence without retrying it.
    bool complete(Ticket ticket, bool success);

    void setShowContent(bool show);
    bool hasResult() const;
    bool shouldDisplay() const;

private:
    Clock::duration quietPeriod_;
    std::uint64_t run_{};
    std::uint64_t revision_{};
    std::uint64_t submitted_{};
    std::optional<TimePoint> lastChange_;
    std::optional<Ticket> inFlight_;
    bool active_{};
    bool hasResult_{};
    bool showContent_{true};
};

}
