#pragma once
#include "audio/AudioTypes.h"
#include <array>
#include "core/Metrics.h"
#include <mutex>
#include <atomic>
namespace myasr::audio {
// One capture writer, one DSP reader. Only commit publishes a staged slot.
class CaptureQueue {
  public:
    CaptureQueue(EndpointFormat, uint32_t maxPacket);
    ~CaptureQueue();
    void observe(Metrics& sink) { metrics_=&sink; }
    bool stage(const CapturedPacket &);
    bool stageIdle(RunKey);
    void commit();
    bool pop(const std::function<void(const CapturedPacket &)> &packet,
             const std::function<void(RunKey)> &idle);
    uint64_t watermark() const { return written_.load(std::memory_order_acquire); }
    uint64_t consumed() const { return read_.load(std::memory_order_acquire); }

  private:
    struct Slot {
        RunKey run;
        SourceSpan span;
        bool silent, idle;
        uint64_t first;
    };
    EndpointFormat format_;
    uint32_t maxPacket_, frameLimit_;
    std::vector<std::byte> pool_, scratch_;
    std::array<Slot, 256> slots_{};
    std::atomic<uint64_t> written_{}, read_{}, readFrames_{};
    uint64_t writeFrames_{};
    Metrics* metrics_{};
    std::mutex statsMutex_;
    std::array<TimePoint,256> times_{};
    uint64_t first_{},last_{};
    size_t bytes_{};
};
class CaptureClock {
  public:
    explicit CaptureClock(EndpointFormat f) : format_(f) {}
    std::optional<SourceSpan> locate(uint64_t frame, uint32_t count, uint64_t qpc, bool timestampError,
                                     bool discontinuity, int64_t receipt);
    void idle() { idle_ = true; }

  private:
    EndpointFormat format_;
    std::optional<SourcePosition> next_;
    std::optional<SourcePosition> anchor_;
    bool idle_{};
};
} // namespace myasr::audio
