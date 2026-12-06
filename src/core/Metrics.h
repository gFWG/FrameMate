#pragma once
#include "core/SessionEvents.h"

namespace myasr::core {
// Values cross the diagnostic boundary by typed metadata only. Bytes refer to queued
// payload/storage, residence uses steady time and source intervals retain their sample clock.
enum class QueueKind { Capture, Local, File, Realtime, Results, Count };
enum class Milestone { State, Prepare, Ready, Cut, Request, Inference, InferenceDone, Final, Frame, Response, Gap };
struct Measurement {
    Milestone kind;
    TurnKey turn{};
    std::optional<SourceSpan> span{};
    int64_t elapsedUs{-1};
    uint64_t revision{};
    int phase{-1}, reason{-1};
    int64_t presented100ns{};
    std::optional<TimePoint> observed{};
    std::optional<bool> finalFrame{};
};
class Metrics {
public:
    virtual ~Metrics() = default;
    virtual void queue(QueueKind, size_t, size_t, std::optional<TimePoint>) {}
    virtual void input(uint64_t) {}
    virtual void dropped(GapReason, const std::optional<SourceSpan>&) {}
    virtual void record(const Measurement&) {}
};
} // namespace myasr::core
