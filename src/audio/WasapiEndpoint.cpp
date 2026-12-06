#include "audio/WasapiEndpoint.h"
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <wrl/implements.h>
#include <cstring>
#include <bit>
#include <system_error>
namespace myasr::audio::native {
void check(HRESULT hr, const char *what) {
    if (FAILED(hr))
        throw std::system_error(hr, std::system_category(), what);
}
Event::Event() : handle_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
    if (!handle_)
        throw std::system_error(GetLastError(), std::system_category(), "create audio event");
}
Event::~Event() { CloseHandle(handle_); }
namespace {
using namespace Microsoft::WRL;
class Notify final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IMMNotificationClient> {
  public:
    explicit Notify(HANDLE signal) : signal_(signal) {}
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow f, ERole r, LPCWSTR) override {
        if (f == eRender && r == eMultimedia)
            SetEvent(signal_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        SetEvent(signal_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
        SetEvent(signal_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        SetEvent(signal_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
        SetEvent(signal_);
        return S_OK;
    }

  private:
    HANDLE signal_;
};
struct FreeCo {
    void operator()(void *p) const { CoTaskMemFree(p); }
};
Identity identify(IMMDevice *device, IAudioClient *client) {
    LPWSTR id{};
    check(device->GetId(&id), "endpoint identity");
    std::unique_ptr<wchar_t, FreeCo> ownedId(id);
    WAVEFORMATEX *mix{};
    check(client->GetMixFormat(&mix), "endpoint mix format");
    std::unique_ptr<WAVEFORMATEX, FreeCo> ownedMix(mix);
    auto bytes = reinterpret_cast<const std::byte *>(mix);
    return {id, {bytes, bytes + sizeof(WAVEFORMATEX) + mix->cbSize}};
}
EndpointFormat decode(const WAVEFORMATEX &wave, EndpointEpoch epoch) {
    GUID subtype{};
    DWORD mask{};
    WORD valid = wave.wBitsPerSample;
    if (wave.wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        wave.cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
        auto &ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE &>(wave);
        valid = ext.Samples.wValidBitsPerSample;
        mask = ext.dwChannelMask;
        subtype = ext.SubFormat;
    } else if (wave.wFormatTag == WAVE_FORMAT_PCM)
        subtype = KSDATAFORMAT_SUBTYPE_PCM;
    else if (wave.wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
        subtype = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    else
        throw std::runtime_error("unsupported wave tag");
    SampleEncoding encoding;
    if (subtype == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)
        encoding = SampleEncoding::Float;
    else if (subtype == KSDATAFORMAT_SUBTYPE_PCM)
        encoding = wave.wBitsPerSample == 8 ? SampleEncoding::UnsignedPcm : SampleEncoding::SignedPcm;
    else
        throw std::runtime_error("unsupported wave subtype");
    EndpointFormat f{epoch, wave.nSamplesPerSec, wave.nChannels, encoding, wave.wBitsPerSample, valid,
                     mask,  wave.nBlockAlign};
    if (!validFormat(f) || uint64_t(f.sampleRate) * f.blockAlign != wave.nAvgBytesPerSec)
        throw std::runtime_error("unsupported mix format");
    return f;
}
int64_t receiptTime() {
    LARGE_INTEGER qpc{}, frequency{};
    QueryPerformanceCounter(&qpc);
    QueryPerformanceFrequency(&frequency);
    return (qpc.QuadPart / frequency.QuadPart) * 10000000 +
           (qpc.QuadPart % frequency.QuadPart) * 10000000 / frequency.QuadPart;
}
} // namespace
Monitor::Monitor(HANDLE changed) {
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator_)),
          "device enumerator");
    callback_ = Microsoft::WRL::Make<Notify>(changed);
    if (!callback_)
        throw std::bad_alloc();
    check(enumerator_->RegisterEndpointNotificationCallback(callback_.Get()),
          "register endpoint notifications");
}
Monitor::~Monitor() { enumerator_->UnregisterEndpointNotificationCallback(callback_.Get()); }
ComPtr<IMMDevice> Monitor::device() const {
    ComPtr<IMMDevice> device;
    check(enumerator_->GetDefaultAudioEndpoint(eRender, eMultimedia, &device), "default render endpoint");
    return device;
}
std::optional<Identity> Monitor::current() const {
    try {
        auto d = device();
        ComPtr<IAudioClient> client;
        check(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client), "inspect endpoint");
        return identify(d.Get(), client.Get());
    } catch (const std::system_error &) {
        return {};
    }
}
Endpoint::Endpoint(Monitor &monitor, EndpointEpoch epoch, HANDLE audio) {
    auto device = monitor.device();
    check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client_), "activate endpoint");
    identity = identify(device.Get(), client_.Get());
    auto wave = reinterpret_cast<const WAVEFORMATEX *>(identity.mix.data());
    format = decode(*wave, epoch);
    clock.emplace(format);
    if (std::popcount(format.channelMask) != format.channels)
        OutputDebugStringW(L"MyASR: endpoint has no usable channel mask; using equal weights.\n");
    ComPtr<IPropertyStore> props;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
        PROPVARIANT name{};
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal)
            friendlyName = name.pwszVal;
        PropVariantClear(&name);
    }
    check(client_->Initialize(AUDCLNT_SHAREMODE_SHARED,
                              AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, wave,
                              nullptr),
          "initialize event loopback");
    check(client_->SetEventHandle(audio), "audio event");
    UINT32 maxPacket{};
    check(client_->GetBufferSize(&maxPacket), "maximum packet");
    queue = std::make_shared<CaptureQueue>(format, maxPacket);
    check(client_->GetService(IID_PPV_ARGS(&capture_)), "capture service");
}
Endpoint::~Endpoint() { stop(); }
void Endpoint::start() {
    check(client_->Start(), "start capture");
    started_ = true;
}
void Endpoint::stop() {
    if (started_)
        client_->Stop();
    started_ = false;
}
bool Endpoint::readable() const {
    UINT32 frames{};
    check(capture_->GetNextPacketSize(&frames), "next capture packet");
    return frames != 0;
}
PacketResult readCapturePacket(ResultInbox &inbox, RunKey run, const std::function<bool()> &readable,
                               const std::function<PacketResult()> &read) {
    if (!inbox.acceptingCapture(run) || !readable())
        return {PacketResult::Status::Empty};
    // The second check claims the read after the potentially slow size query.
    // Its staged slot is private until publishCapture admits the commit.
    if (!inbox.acceptingCapture(run))
        return {PacketResult::Status::Empty};
    return read();
}
PacketResult Endpoint::read(ResultInbox &inbox, RunKey run) {
    return readCapturePacket(inbox, run, [this] { return readable(); }, [this, run] { return stage(run); });
}
PacketResult Endpoint::stage(RunKey run) {
    using Status = PacketResult::Status;
    BYTE *data{};
    UINT32 frames{};
    DWORD flags{};
    UINT64 position{}, qpc{};
    auto hr = capture_->GetBuffer(&data, &frames, &flags, &position, &qpc);
    if (hr == AUDCLNT_S_BUFFER_EMPTY)
        return {Status::Empty};
    check(hr, "get capture buffer");
    struct DriverLease {
        IAudioCaptureClient *owner;
        UINT32 frames;
        ~DriverLease() {
            if (owner)
                owner->ReleaseBuffer(frames);
        }
        void release() {
            auto *p = std::exchange(owner, nullptr);
            check(p->ReleaseBuffer(frames), "release capture buffer");
        }
    } lease{capture_.Get(), frames};
    if (!frames) {
        lease.release();
        return {Status::Empty};
    }
    const bool error = (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) != 0;
    auto span =
        clock->locate(position, frames, qpc, error, (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0,
                      error ? receiptTime() : 0);
    if (!span) {
        lease.release();
        return {Status::Gap};
    }
    bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
    std::span<const std::byte> bytes;
    if (!silent) {
        if (!data)
            throw std::runtime_error("missing capture payload");
        bytes = {reinterpret_cast<const std::byte *>(data), size_t(frames) * format.blockAlign};
    }
    bool ok = queue->stage({run, *span, silent, bytes});
    lease.release();
    return {ok ? Status::Data : Status::Full, span};
}
} // namespace myasr::audio::native
