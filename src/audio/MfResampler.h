#pragma once
#include <windows.h>
#include <system_error>
#include <memory>
#include <vector>
#include <span>
#include <cstdint>
namespace myasr::audio {
class MediaFoundationUnavailable : public std::system_error {
  public:
    using std::system_error::system_error;
};
class MfRuntime {
  public:
    using ModuleLoader = HMODULE (*)();
    explicit MfRuntime(ModuleLoader = nullptr);
    ~MfRuntime();
    MfRuntime(const MfRuntime &) = delete;
    struct Api;
    std::unique_ptr<Api> api;
};
class MfResampler {
  public:
    MfResampler(MfRuntime &, uint32_t sourceRate, uint32_t targetRate);
    ~MfResampler();
    void push(std::span<const float>, std::vector<float> &output);
    void drain(std::vector<float> &output);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace myasr::audio
