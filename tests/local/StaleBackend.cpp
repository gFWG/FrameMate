#include <ggml-backend-impl.h>

// The calls are safe even with the unfixed loader. It then incorrectly
// registers this zero-device backend and skips the valid second candidate.
extern "C" __declspec(dllexport) int ggml_backend_score() { return 1; }

extern "C" __declspec(dllexport) ggml_backend_reg_t ggml_backend_init() {
    static ggml_backend_reg registration{
        GGML_BACKEND_API_VERSION - 1,
        {[](ggml_backend_reg_t) { return "obsolete-test-backend"; },
         [](ggml_backend_reg_t) -> size_t { return 0; }, nullptr, nullptr},
        nullptr
    };
    return &registration;
}
