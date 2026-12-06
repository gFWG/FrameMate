#pragma once
#include "audio/AudioTypes.h"
#include "core/ResultInbox.h"
#include "resources/ModelStore.h"
#include <atomic>

namespace myasr::local {
using namespace core;
using audio::Segment;
using resources::ModelLease;
using Decoded = std::variant<std::string, GapReason>;
using Decode = std::function<Decoded(const Segment &, const std::atomic_bool &)>;
using EngineFactory = std::function<Decode(ModelLease &, const std::string &)>;
Decode whisperEngine(ModelLease &, const std::string &language);

class WhisperWorker {
  public:
    explicit WhisperWorker(ResultInbox &, EngineFactory = whisperEngine);
    ~WhisperWorker();
    // The controller waits for Released before acquiring the next lease.
    void prepare(std::shared_ptr<ModelLease>, std::string language);
    // These two callbacks can run under inbox admission. They only enqueue.
    void enqueue(Segment);
    void end(audio::EndOfInput);
    void cancel(RunKey);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace myasr::local
