#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

namespace myasr::ocr {

// All observations, timer ticks and worker completions run on the GUI thread.
class SentenceGate {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    struct Ticket {
        std::uint64_t run{};
        std::uint64_t revision{};
        TimePoint submitted{};
        TimePoint frameChanged{};
        friend bool operator==(const Ticket&, const Ticket&) = default;
    };

    static constexpr auto launchDelay = std::chrono::milliseconds(75);
    static constexpr auto probeInterval = std::chrono::milliseconds(250);
    static constexpr auto steadyInterval = std::chrono::milliseconds(500);

    void beginRun();
    void stop();
    void observe(TimePoint time, bool changed, bool steady = false);
    void setSteady(bool steady, TimePoint time);
    void onDialogueCleared(TimePoint time);
    void requestFollowUp(TimePoint time, std::chrono::milliseconds delay);
    bool refresh(TimePoint time);
    void confirm();

    std::optional<TimePoint> deadline() const;
    std::optional<Ticket> takeReady(TimePoint time);
    bool complete(Ticket ticket);

private:
    std::optional<TimePoint> nextDue() const;

    std::uint64_t run_{}, revision_{};
    std::optional<TimePoint> lastChange_, lastSubmit_, due_, followUp_;
    TimePoint limit_{};
    std::optional<Ticket> inFlight_;
    bool active_{};
    bool steady_{};
};

}
