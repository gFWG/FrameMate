#include "audio/Segmenter.h"
#include "local/CpuBackend.h"
#include <algorithm>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <whisper.h>

namespace myasr::audio {
namespace {
thread_local bool *vadError = nullptr;
void engineLog(ggml_log_level level, const char *, void *) {
    if (vadError && level == GGML_LOG_LEVEL_ERROR)
        *vadError = true;
}

class Silero final : public VadDetector {
    std::unique_ptr<whisper_vad_context, decltype(&whisper_vad_free)> ctx{nullptr, whisper_vad_free};

  public:
    explicit Silero(const std::filesystem::path &path) {
        installWhisperLogHook();
        if (!local::ensureCpuBackend()) throw std::runtime_error("Compatible CPU backend unavailable");
        auto params = whisper_vad_default_context_params();
        params.use_gpu = false;
        params.n_threads = 1;
        auto utf8 = path.u8string();
        ctx.reset(
            whisper_vad_init_from_file_with_params(reinterpret_cast<const char *>(utf8.c_str()), params));
        if (!ctx)
            throw std::runtime_error("VAD initialization failed");
    }
    void reset() override { whisper_vad_reset_state(ctx.get()); }
    std::vector<float> detect(std::span<const float> input) override {
        if (input.empty() || input.size() % vadWindow || input.size() > INT_MAX)
            throw std::invalid_argument("invalid VAD batch size");
        if (!checkedVadCall([&] {
                return whisper_vad_detect_speech_no_reset(ctx.get(), input.data(),
                                                          static_cast<int>(input.size()));
            }))
            throw std::runtime_error("VAD computation failed");
        const auto n = whisper_vad_n_probs(ctx.get());
        auto data = whisper_vad_probs(ctx.get());
        if (!data || n != input.size() / vadWindow ||
            !std::all_of(data, data + n, [](float v) { return v >= 0.f && v <= 1.f; }))
            throw std::runtime_error("invalid VAD output");
        return {data, data + n};
    }
};
} // namespace
void installWhisperLogHook() {
    static std::once_flag once;
    std::call_once(once, [] { whisper_log_set(engineLog, nullptr); });
}
bool checkedVadCall(const std::function<bool()> &call) {
    bool error = false;
    struct Restore {
        bool *old;
        ~Restore() { vadError = old; }
    } restore{vadError};
    vadError = &error;
    return call() && !error;
}
std::unique_ptr<VadDetector> makeSileroVad(const std::filesystem::path &path) {
    return std::make_unique<Silero>(path);
}
} // namespace myasr::audio
