#pragma once
#include "audio/CaptureQueue.h"
#include "core/ResultInbox.h"
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
namespace myasr::audio::native {
using Microsoft::WRL::ComPtr;
void check(HRESULT, const char *);
class Event {
  public:
    Event();
    ~Event();
    Event(const Event &) = delete;
    operator HANDLE() const { return handle_; }
    void signal() const { SetEvent(handle_); }

  private:
    HANDLE handle_;
};
struct Identity {
    std::wstring id;
    std::vector<std::byte> mix;
    bool operator==(const Identity &) const = default;
};
class Monitor {
  public:
    explicit Monitor(HANDLE changed);
    ~Monitor();
    std::optional<Identity> current() const;
    ComPtr<IMMDevice> device() const;

  private:
    ComPtr<IMMDeviceEnumerator> enumerator_;
    ComPtr<IMMNotificationClient> callback_;
};
struct PacketResult {
    enum class Status { Empty, Data, Gap, Full } status;
    std::optional<SourceSpan> source;
};
PacketResult readCapturePacket(ResultInbox &, RunKey, const std::function<bool()> &readable,
                               const std::function<PacketResult()> &read);
class Endpoint {
  public:
    Endpoint(Monitor &, EndpointEpoch, HANDLE audio);
    ~Endpoint();
    void start();
    void stop();
    bool readable() const;
    PacketResult read(ResultInbox &, RunKey);
    Identity identity;
    std::wstring friendlyName;
    EndpointFormat format{};
    std::shared_ptr<CaptureQueue> queue;
    std::optional<CaptureClock> clock;

  private:
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioCaptureClient> capture_;
    PacketResult stage(RunKey);
    bool started_{};
};
} // namespace myasr::audio::native
