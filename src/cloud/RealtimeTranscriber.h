#pragma once
#include "audio/AudioTypes.h"
#include "net/WinHttpTransport.h"

namespace myasr::cloud {
// One instance per PrepareRoute. Keep the transport and inbox alive through Released.
// enqueue/end can be called from the processor under the inbox admission lock.
class RealtimeTranscriber {
  public:
    RealtimeTranscriber(
        core::ResultInbox &, net::Transport &, core::PrepareRoute,
        core::Clock = std::chrono::steady_clock::now,
        std::function<std::chrono::system_clock::time_point()> = std::chrono::system_clock::now);
    ~RealtimeTranscriber();
    void enqueue(audio::Audio24);
    void enqueue(audio::Cut);
    void end(audio::EndOfInput);
    void cutAndDrain(core::CutAndDrain);
    void cancel(core::RunKey);
    void clockChanged();

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace myasr::cloud
