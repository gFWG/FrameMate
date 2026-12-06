#include "local/CpuBackend.h"
#include <ggml-backend-impl.h>
#include <windows.h>
#include <iostream>

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 1;
    auto stale = LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!stale) return 2;
    auto init = reinterpret_cast<ggml_backend_init_t>(GetProcAddress(stale, "ggml_backend_init"));
    auto score = reinterpret_cast<ggml_backend_score_t>(GetProcAddress(stale, "ggml_backend_score"));
    const auto reg = init ? init() : nullptr;
    const bool incompatible = score && score() > 0 && reg && reg->api_version != GGML_BACKEND_API_VERSION;
    FreeLibrary(stale);
    if (!incompatible) return 3;

    if (!myasr::local::ensureCpuBackend() || GetModuleHandleW(L"ggml-cpu-haswell.dll") ||
        !GetModuleHandleW(L"ggml-cpu-sse42.dll") || ggml_backend_reg_count() != 1 ||
        !ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU)) {
        std::cerr << "Expected the stale module to unload and the SSE4.2 CPU device to register.\n";
        return 4;
    }
    return 0;
}
