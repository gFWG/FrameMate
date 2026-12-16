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
        friend bool operator==(const Ticket&, const Ticket&) = default;
    };

    void beginRun();
    void stop();
    void observe(TimePoint time, bool changed);
    bool refresh(TimePoint time);
    void confirm();

    std::optional<TimePoint> deadline() const;
    std::optional<Ticket> takeReady(TimePoint time);
    bool complete(Ticket ticket);

private:
    static constexpr auto quiet = std::chrono::milliseconds(250);
    static constexpr auto interval = std::chrono::milliseconds(500);
    std::uint64_t run_{}, revision_{};
    std::optional<TimePoint> lastChange_, due_;
    TimePoint limit_{};
    std::optional<Ticket> inFlight_;
    bool active_{};
};

}
