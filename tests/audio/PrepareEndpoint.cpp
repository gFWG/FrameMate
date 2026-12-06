#include "audio/WasapiCapture.h"
#include "core/SessionController.h"
#include <windows.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdio>
#include <thread>
using namespace myasr::audio;
using namespace std::chrono_literals;
namespace {
HRESULT defaultRenderEndpoint() {
    auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr))
        return hr;
    {
        Microsoft::WRL::ComPtr<IMMDeviceEnumerator> devices;
        hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices));
        Microsoft::WRL::ComPtr<IMMDevice> endpoint;
        if (SUCCEEDED(hr))
            hr = devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &endpoint);
    }
    CoUninitialize();
    return hr;
}
} // namespace
int main() {
    auto hr = defaultRenderEndpoint();
    if (hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
        return 77;
    if (FAILED(hr))
        return 1;
    SessionController session{std::chrono::steady_clock::now, [] {}};
    std::atomic_bool prepared = false, gotAudio = false, sealed = false, emptyEnd = false;
    bool startRequested = false;
    WasapiCapture owner(session.inbox(),
                        {[&](const PrepareProcessor &p) { prepared = validFormat(p.format); },
                         [&](Processed) { gotAudio = true; },
                         [&](RunKey, CutReason why) { sealed = why == CutReason::Drain; },
                         [&](EndOfInput end) { emptyEnd = sealed && !end.cutoff; }});
    auto dispatch = [&](Effects effects) {
        for (const auto &effect : effects) {
            // Exercise real preparation and draining without starting playback capture.
            if (std::holds_alternative<StartCapture>(effect))
                startRequested = true;
            else
                owner.dispatch(effect);
        }
    };
    auto pumpUntil = [&](auto predicate) {
        auto until = std::chrono::steady_clock::now() + 3s;
        while (!predicate() && std::chrono::steady_clock::now() < until) {
            dispatch(session.consumeBatch());
            std::this_thread::sleep_for(5ms);
        }
        return predicate();
    };
    SessionSettings settings;
    dispatch(session.dispatch(SettingsLoaded{settings}));
    dispatch(session.dispatch(DesktopAvailable{true}));
    auto run = *session.snapshot().run;
    dispatch(session.dispatch(RouteReady{run}));
    bool ok = pumpUntil([&] { return startRequested; }) && prepared;
    // Starting and Running both allow a same-generation first packet. The idle
    // driver has admitted zero frames when the settings boundary freezes input.
    dispatch(session.dispatch(Started{run}));
    settings.language = "en";
    dispatch(session.dispatch(SettingsCommitted{1, 1, settings}));
    ok = pumpUntil([&] { return emptyEnd.load(); }) && ok;
    dispatch(session.dispatch(Exit{}));
    session.dispatch(Released{run, Owner::Route});
    ok = pumpUntil([&] { return session.snapshot().outstandingOwners == 0; }) && ok;
    if (!ok || gotAudio) {
        std::fprintf(stderr, "real preparation, empty ordered drain and release must complete\n");
        return 1;
    }
}
