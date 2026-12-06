#pragma once
#include "core/SessionEvents.h"
#include <span>
#include <memory>

namespace myasr::audio {
using namespace myasr::core;

// Borrowed read-only view, valid until the synchronous packet consumer returns.
// A silent driver packet has real source frames and no payload.
struct CapturedPacket {
    RunKey run;
    SourceSpan source;
    bool silent;
    std::span<const std::byte> bytes;
};
template <class T> using Buffer = std::shared_ptr<const std::vector<T>>;
// Origins of this continuous interval, including intervals resumed after idle.
struct SampleOrigin {
    uint64_t sourceFrame{}, targetSample{};
};
struct Block16 {
    RunKey run;
    SourceSpan source;
    uint64_t begin16;
    Buffer<float> samples;
    SampleOrigin origin;
};
struct Audio24 {
    RunKey run;
    SourceSpan source;
    uint64_t begin24;
    Buffer<std::byte> pcm16le;
    SampleOrigin origin;
};
enum class CutReason { Silence, Window, Limit, Idle, Drain };
struct Cut {
    RunKey run;
    uint64_t end24;
    CutReason reason;
};
struct SpeechEvidence {
    uint64_t begin16, end16;
};
struct Segment {
    TurnKey turn;
    SourceSpan source;
    uint64_t begin16, end16;
    Buffer<float> samples;
    std::optional<SpeechEvidence> evidence{};
};
struct CaptureEnd {
    RunKey run;
    uint64_t packetWatermark;
    std::optional<SourcePosition> cutoff;
};
struct EndOfInput {
    RunKey run;
    std::optional<SourcePosition> cutoff;
};
using Processed = std::variant<Block16, Audio24>;
using Output = std::function<void(Processed)>;
bool validFormat(const EndpointFormat &);
std::vector<float> downmix(const EndpointFormat &, const CapturedPacket &);
std::int16_t quantize(float);
class AudioProcessor {
  public:
    AudioProcessor(PrepareProcessor, Output);
    ~AudioProcessor();
    void push(const CapturedPacket &);
    // Drain a continuous interval. A subsequent packet starts a fresh filter with
    // the same cumulative output indices and its own source anchor.
    void finishInterval();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace myasr::audio
