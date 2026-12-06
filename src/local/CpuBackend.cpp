#include "local/CpuBackend.h"
#include <ggml-backend-impl.h>
#include <windows.h>
#include <array>
#include <filesystem>

namespace myasr::local {
namespace {
bool registerLocalCpu() {
    std::array<wchar_t, 32768> executable{};
    const auto length = GetModuleFileNameW(nullptr, executable.data(), DWORD(executable.size()));
    if (!length || length >= executable.size()) return false;
    const auto directory = std::filesystem::path(executable.data()).parent_path();
    for (const auto name : {L"ggml-cpu-haswell.dll", L"ggml-cpu-sse42.dll"}) {
        const auto candidate = directory / name;
        auto module = LoadLibraryExW(candidate.c_str(), nullptr,
                                     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) continue;
        const auto score = reinterpret_cast<ggml_backend_score_t>(GetProcAddress(module, "ggml_backend_score"));
        const auto init = reinterpret_cast<ggml_backend_init_t>(GetProcAddress(module, "ggml_backend_init"));
        if (score && init && score() > 0) {
            const auto registration = init();
            if (registration && registration->api_version == GGML_BACKEND_API_VERSION) {
                ggml_backend_register(registration);
                // The registry retains function pointers until process teardown.
                return true;
            }
        }
        FreeLibrary(module);
    }
    return false;
}
}
bool ensureCpuBackend() {
    static const bool available = registerLocalCpu();
    return available;
}
}
