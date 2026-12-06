#pragma once
#include "audio/AudioTypes.h"
#include "net/WinHttpTransport.h"

namespace myasr::cloud {
using WallClock = std::function<std::chrono::system_clock::time_point()>;
// One owner per PrepareRoute. Keep inbox and transport alive through Released.
// Audio callbacks may enqueue/end under ResultInbox's admission lock.
class FileTranscriber {
  public:
    FileTranscriber(core::ResultInbox &, net::Transport &, core::PrepareRoute,
                    core::Clock = std::chrono::steady_clock::now, WallClock = std::chrono::system_clock::now);
    ~FileTranscriber();
    void enqueue(audio::Segment);
    void end(audio::EndOfInput);
    void cutAndDrain(core::CutAndDrain);
    void cancel(core::RunKey);
    void clockChanged(); // wakes the same deadline loop after a virtual clock advance
  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace myasr::cloud
