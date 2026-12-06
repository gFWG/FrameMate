#pragma once
#include "audio/AudioTypes.h"
#include "core/ResultInbox.h"
namespace myasr::audio {
// All callbacks run serially on the processor thread. prepare completes any
// downstream DSP setup before ProcessorReady. end only enqueues its immutable
// marker, synchronously under the inbox gate; it must never re-enter the inbox.
struct AudioCallbacks {
    std::function<void(const PrepareProcessor &)> prepare;
    Output output;
    std::function<void(RunKey, CutReason)> seal;
    std::function<void(EndOfInput)> end;
    std::function<void(RunKey)> release;
};
// Owned by composition, destroyed after Exit and all worker releases.
class WasapiCapture {
  public:
    WasapiCapture(ResultInbox &, AudioCallbacks);
    ~WasapiCapture();
    void dispatch(const Effect &);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace myasr::audio
