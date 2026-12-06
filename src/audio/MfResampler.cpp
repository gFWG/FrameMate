#include "audio/MfResampler.h"
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <system_error>
namespace myasr::audio {
using Microsoft::WRL::ComPtr;
namespace {
void check(HRESULT hr, const char *what) {
    if (FAILED(hr))
        throw std::system_error(hr, std::system_category(), what);
}
template <class T> T load(HMODULE dll, const char *name) {
    auto p = GetProcAddress(dll, name);
    if (!p)
        throw MediaFoundationUnavailable(GetLastError(), std::system_category(), name);
    return reinterpret_cast<T>(p);
}
} // namespace
struct MfRuntime::Api {
    HMODULE dll{};
    bool com{}, started{};
    decltype(&MFShutdown) shutdown{};
    decltype(&MFCreateMediaType) type{};
    decltype(&MFCreateSample) sample{};
    decltype(&MFCreateAlignedMemoryBuffer) buffer{};
    ~Api() {
        if (started)
            shutdown();
        if (dll)
            FreeLibrary(dll);
        if (com)
            CoUninitialize();
    }
};
MfRuntime::MfRuntime(ModuleLoader loader) : api(std::make_unique<Api>()) {
    check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "audio MTA");
    api->com = true;
    api->dll = loader ? loader() : LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!api->dll)
        throw MediaFoundationUnavailable(GetLastError(), std::system_category(), "mfplat");
    api->shutdown = load<decltype(api->shutdown)>(api->dll, "MFShutdown");
    api->type = load<decltype(api->type)>(api->dll, "MFCreateMediaType");
    api->sample = load<decltype(api->sample)>(api->dll, "MFCreateSample");
    api->buffer = load<decltype(api->buffer)>(api->dll, "MFCreateAlignedMemoryBuffer");
    const auto hr = load<decltype(&MFStartup)>(api->dll, "MFStartup")(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(hr))
        throw MediaFoundationUnavailable(hr, std::system_category(), "MFStartup");
    api->started = true;
}
MfRuntime::~MfRuntime() = default;
struct MfResampler::Impl {
    MfRuntime::Api &api;
    ComPtr<IMFTransform> transform;
    MFT_OUTPUT_STREAM_INFO outInfo{};
    uint32_t rate;
    uint64_t consumed{};
    Impl(MfRuntime &rt, uint32_t in, uint32_t out) : api(*rt.api), rate(in) {
        const auto hr = CoCreateInstance(CLSID_CResamplerMediaObject, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(&transform));
        if (hr == REGDB_E_CLASSNOTREG || hr == CLASS_E_CLASSNOTAVAILABLE || hr == CO_E_DLLNOTFOUND ||
            hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND))
            throw MediaFoundationUnavailable(hr, std::system_category(), "audio resampler");
        check(hr, "audio resampler");
        auto setType = [&](uint32_t hz, bool input) {
            ComPtr<IMFMediaType> t;
            check(api.type(&t), "media type");
            check(t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio), "major type");
            check(t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float), "float");
            for (const auto &[guid, val] :
                 std::initializer_list<std::pair<GUID, UINT32>>{{MF_MT_AUDIO_NUM_CHANNELS, 1},
                                                                {MF_MT_AUDIO_CHANNEL_MASK, 4},
                                                                {MF_MT_AUDIO_SAMPLES_PER_SECOND, hz},
                                                                {MF_MT_AUDIO_BITS_PER_SAMPLE, 32},
                                                                {MF_MT_AUDIO_BLOCK_ALIGNMENT, 4},
                                                                {MF_MT_AUDIO_AVG_BYTES_PER_SECOND, hz * 4},
                                                                {MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE}})
                check(t->SetUINT32(guid, val), "audio attributes");
            check(input ? transform->SetInputType(0, t.Get(), 0) : transform->SetOutputType(0, t.Get(), 0),
                  "set type");
        };
        setType(in, true);
        setType(out, false);
        check(transform->GetOutputStreamInfo(0, &outInfo), "output requirements");
        check(transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0), "begin stream");
        check(transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0), "start stream");
    }
    ComPtr<IMFSample> makeSample(DWORD bytes, DWORD alignment) {
        ComPtr<IMFSample> s;
        ComPtr<IMFMediaBuffer> b;
        check(api.sample(&s), "sample");
        check(api.buffer(bytes, alignment, &b), "sample storage");
        check(s->AddBuffer(b.Get()), "attach storage");
        return s;
    }
    void collect(std::vector<float> &dst) {
        while (true) {
            ComPtr<IMFSample> ours;
            if (!(outInfo.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES))
                ours = makeSample(std::max<DWORD>(32768, outInfo.cbSize), outInfo.cbAlignment);
            MFT_OUTPUT_DATA_BUFFER output{0, ours.Get()};
            DWORD status{};
            HRESULT hr = transform->ProcessOutput(0, 1, &output, &status);
            ComPtr<IMFCollection> events;
            events.Attach(output.pEvents);
            ComPtr<IMFSample> provided;
            if (output.pSample != ours.Get())
                provided.Attach(output.pSample);
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                return;
            check(hr, "resample output");
            if (!output.pSample)
                throw std::runtime_error("empty resampler output");
            ComPtr<IMFMediaBuffer> buf;
            check(output.pSample->ConvertToContiguousBuffer(&buf), "output storage");
            DWORD n{};
            check(buf->GetCurrentLength(&n), "output size");
            if (!n || n % sizeof(float))
                throw std::runtime_error("invalid resampler output length");
            const auto prev = dst.size();
            dst.resize(prev + n / sizeof(float));
            BYTE *data{};
            check(buf->Lock(&data, nullptr, nullptr), "read output");
            std::memcpy(dst.data() + prev, data, n);
            check(buf->Unlock(), "unlock output");
        }
    }
};
MfResampler::MfResampler(MfRuntime &rt, uint32_t a, uint32_t b) : impl_(std::make_unique<Impl>(rt, a, b)) {}
MfResampler::~MfResampler() = default;
void MfResampler::push(std::span<const float> src, std::vector<float> &dst) {
    auto &p = *impl_;
    if (src.empty())
        return;
    auto n = static_cast<DWORD>(src.size_bytes());
    auto input = p.makeSample(n, 0);
    ComPtr<IMFMediaBuffer> b;
    check(input->GetBufferByIndex(0, &b), "input storage");
    BYTE *data{};
    check(b->Lock(&data, nullptr, nullptr), "write input");
    std::memcpy(data, src.data(), n);
    check(b->Unlock(), "unlock input");
    check(b->SetCurrentLength(n), "input size");
    auto timestamp = [&](uint64_t frames) {
        return static_cast<LONGLONG>(frames / p.rate * 10000000 + (frames % p.rate) * 10000000 / p.rate);
    };
    check(input->SetSampleTime(timestamp(p.consumed)), "sample time");
    check(input->SetSampleDuration(timestamp(p.consumed + src.size()) - timestamp(p.consumed)),
          "sample duration");
    HRESULT hr = p.transform->ProcessInput(0, input.Get(), 0);
    if (hr == MF_E_NOTACCEPTING) {
        p.collect(dst);
        hr = p.transform->ProcessInput(0, input.Get(), 0);
    }
    check(hr, "resample input");
    p.consumed += src.size();
    p.collect(dst);
}
void MfResampler::drain(std::vector<float> &dst) {
    check(impl_->transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0), "end stream");
    check(impl_->transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0), "drain");
    impl_->collect(dst);
}
} // namespace myasr::audio
