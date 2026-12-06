#include "audio/WasapiCapture.h"
#include "audio/MfResampler.h"
#include "desktop/DesktopViewModel.h"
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
int main(int argc, char **argv) {
    const bool missingExport = argc > 1 && std::string_view(argv[1]) == "exports";
    const bool missing = missingExport || (argc > 1 && std::string_view(argv[1]) == "missing");
    const bool badDsp = argc > 1 && std::string_view(argv[1]) == "dsp";
    const bool throwingRelease = argc > 1 && std::string_view(argv[1]) == "release";
    std::atomic_int releases{};
    auto hr = defaultRenderEndpoint();
    if (hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
        return 77;
    if (FAILED(hr))
        return 1;
    SessionController session{std::chrono::steady_clock::now, [] {}};
    std::atomic_bool prepared = false, gotAudio = false, sealed = false, emptyEnd = false;
    bool startRequested = false;
    WasapiCapture owner(session.inbox(), {[&](const PrepareProcessor &p) {
                                              if (missingExport) {
                                                  MfRuntime absentExport([] {
                                                      return LoadLibraryExW(L"kernel32.dll", nullptr,
                                                                            LOAD_LIBRARY_SEARCH_SYSTEM32);
                                                  });
                                              }
                                              if (missing) {
                                                  MfRuntime simulated([]() -> HMODULE {
                                                      SetLastError(ERROR_MOD_NOT_FOUND);
                                                      return nullptr;
                                                  });
                                              }
                                              if (badDsp)
                                                  throw std::runtime_error("detector initialization failed");
                                              prepared = validFormat(p.format);
                                          },
                                          [&](Processed) { gotAudio = true; },
                                          [&](RunKey, CutReason why) { sealed = why == CutReason::Drain; },
                                          [&](EndOfInput end) { emptyEnd = sealed && !end.cutoff; },
                                          [&](RunKey) {
                                              ++releases;
                                              if (throwingRelease)
                                                  throw std::runtime_error("release failed");
                                          }});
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
    if (missing || badDsp) {
        bool failed = pumpUntil([&] { return session.snapshot().phase == Phase::Waiting; });
        myasr::desktop::DesktopViewModel model;
        model.refresh(session.snapshot());
        const auto status = model.view().value("status").toString();
        const bool repair = status.contains("Media Feature Pack");
        const bool typed =
            session.snapshot().wait == (badDsp ? WaitReason::Configuration : WaitReason::MediaFoundation);
        session.dispatch(Released{run, Owner::Route});
        dispatch(session.dispatch(Exit{}));
        bool released = pumpUntil([&] { return session.snapshot().outstandingOwners == 0; });
        if (!failed || !released || repair != missing || !typed || releases != 1) {
            std::fprintf(stderr, "media startup must provide a distinct visible repair action\n");
            return 1;
        }
        return 0;
    }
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
    if (!ok || gotAudio || releases != 1) {
        std::fprintf(stderr, "real preparation, empty ordered drain and release must complete\n");
        return 1;
    }
}
