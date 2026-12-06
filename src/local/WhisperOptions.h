#pragma once
#include <whisper.h>
#include <algorithm>
#include <atomic>
#include <thread>

namespace myasr::local::detail {
inline whisper_full_params decodeParams(const char *language, const std::atomic_bool &abort) {
    auto params = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    const auto cores = std::thread::hardware_concurrency();
    params.n_threads = cores > 1 ? int(std::min(4u, cores - 1)) : 1;
    params.temperature = 0;
    params.temperature_inc = 0;
    params.greedy.best_of = 1;
    params.language = language;
    params.translate = params.detect_language = params.vad = false;
    params.no_context = true;
    params.print_realtime = params.print_progress = params.print_special = params.print_timestamps = false;
    params.abort_callback = [](void *p) { return static_cast<const std::atomic_bool *>(p)->load(); };
    params.abort_callback_user_data = const_cast<std::atomic_bool *>(&abort);
    return params;
}
} // namespace myasr::local::detail
