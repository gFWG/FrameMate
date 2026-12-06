#pragma once
#include "audio/WasapiCapture.h"
#include <filesystem>

namespace myasr::audio {
inline constexpr size_t vadWindow = 512;
class VadDetector {
  public:
    virtual ~VadDetector() = default;
    virtual std::vector<float> detect(std::span<const float> windows) = 0;
    virtual void reset() = 0;
};
// Shared with the recognition worker; safe to call before either engine starts.
void installWhisperLogHook();
bool checkedVadCall(const std::function<bool()> &);
std::unique_ptr<VadDetector> makeSileroVad(const std::filesystem::path &);
struct SegmentOutput {
    std::function<bool(Open)> open;
    std::function<void(Segment)> segment;
    std::function<void(Audio24)> audio;
    std::function<void(Cut)> cut;
};
class Segmenter {
  public:
    Segmenter(PrepareProcessor, std::unique_ptr<VadDetector>, SegmentOutput);
    ~Segmenter();
    void push(Processed);
    void seal(CutReason);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
// Returned callbacks belong to one audio worker. Downstream functions only
// enqueue immutable values under admission, and never re-enter ResultInbox.
AudioCallbacks segmentationCallbacks(ResultInbox &, std::filesystem::path model, std::function<void(Segment)>,
                                     std::function<void(Audio24)>, std::function<void(Cut)>,
                                     std::function<void(EndOfInput)>);
} // namespace myasr::audio
