#include "audio/WasapiEndpoint.h"
#include "core/SessionController.h"
#include <latch>
#include <future>
#include <thread>
#include <stdexcept>
#include <cstdio>
using namespace myasr::audio;
static void check(bool ok, const char *what) {
    if (!ok)
        throw std::runtime_error(what);
}
void gatedRead(bool freeze) {
    using namespace myasr::audio::native;
    SessionController s(std::chrono::steady_clock::now, [] {});
    SessionSettings cfg;
    s.dispatch(SettingsLoaded{cfg});
    s.dispatch(DesktopAvailable{true});
    const auto run = *s.snapshot().run;
    s.dispatch(EndpointReady{run, {1, 16000, 1, SampleEncoding::Float, 32, 32, 4, 4}});
    s.dispatch(ProcessorReady{run});
    s.dispatch(RouteReady{run});
    s.dispatch(Started{run});
    std::latch inQuery(1), resume(1);
    int reads = 0;
    PacketResult result{};
    std::jthread driver([&] {
        result = readCapturePacket(
            s.inbox(), run,
            [&] {
                inQuery.count_down();
                resume.wait();
                return true;
            },
            [&] {
                ++reads;
                return PacketResult{PacketResult::Status::Data};
            });
    });
    inQuery.wait();
    if (freeze) {
        cfg.language = "en";
        s.dispatch(SettingsCommitted{1, 1, cfg});
    } else
        s.dispatch(Visibility{false});
    resume.count_down();
    driver.join();
    check(reads == 0 && result.status == PacketResult::Status::Empty,
          "retired capture queried size but must not read");
}
void gatedDriverRead(bool freeze) {
    using namespace myasr::audio::native;
    using namespace std::chrono_literals;
    SessionController s(std::chrono::steady_clock::now, [] {});
    SessionSettings cfg;
    s.dispatch(SettingsLoaded{cfg});
    s.dispatch(DesktopAvailable{true});
    const auto run = *s.snapshot().run;
    EndpointFormat format{1, 16000, 1, SampleEncoding::SignedPcm, 16, 16, 4, 2};
    s.dispatch(EndpointReady{run, format});
    s.dispatch(ProcessorReady{run});
    s.dispatch(RouteReady{run});
    s.dispatch(Started{run});
    CaptureQueue queue(format, 100);
    std::latch inRead(1), resume(1);
    bool committed = false;
    std::jthread driver([&] {
        auto result = readCapturePacket(s.inbox(), run, [] { return true; }, [&] {
            inRead.count_down();
            resume.wait();
            int16_t samples[2]{1, 2};
            SourceSpan span{1, 16000, 0, 2};
            if (!queue.stage({run, span, false, std::as_bytes(std::span(samples))}))
                return PacketResult{PacketResult::Status::Full, span};
            return PacketResult{PacketResult::Status::Data, span};
        });
        if (result.status == PacketResult::Status::Data)
            committed = s.inbox().publishCapture(run, {1, 16000, 2}, [&] { queue.commit(); });
    });
    inRead.wait();
    auto ui = std::async(std::launch::async, [&] {
        if (freeze) {
            cfg.language = "en";
            s.dispatch(SettingsCommitted{1, 1, cfg});
        } else {
            s.dispatch(Visibility{false});
        }
    });
    const bool returned = ui.wait_for(2s) == std::future_status::ready;
    bool denied = false;
    if (returned) {
        bool queried = false;
        auto next = readCapturePacket(s.inbox(), run, [&] { queried = true; return true; },
                                      [] { return PacketResult{PacketResult::Status::Data}; });
        denied = !queried && next.status == PacketResult::Status::Empty &&
                 !s.inbox().publishCaptureGap({run, {}, GapReason::InputDiscontinuity});
    }
    resume.count_down();
    ui.get();
    driver.join();
    int uploads = 0;
    queue.pop([&](const auto &) { ++uploads; }, {});
    check(returned && denied && !committed && queue.watermark() == 0 && uploads == 0,
          "freeze or revoke must not wait for a driver read or admit its staged packet");
}
int main() {
    try {
        gatedRead(true);
        gatedRead(false);
        gatedDriverRead(true);
        gatedDriverRead(false);
        EndpointFormat f{7, 16000, 1, SampleEncoding::SignedPcm, 16, 16, 4, 2};
        CaptureClock c(f);
        auto first = c.locate(100, 32, 400, true, true, 500);
        check(first && first->beginFrame == 0 && first->beginTime == SourceTime{500, true},
              "first timestamp fallback");
        auto second = c.locate(32, 16, 25000, false, false, 999);
        check(second && second->beginTime == SourceTime{25000, false}, "trusted anchor recovery");
        check(!c.locate(47, 2, 0, false, false, 0), "device regression must break");
        c.idle();
        check(!c.locate(47, 2, 0, false, false, 0), "backward device position after idle must break");
        check(c.locate(100000, 1, 900000, false, false, 0).has_value(), "idle source reanchor");
        check(!c.locate(100001, 1, 0, false, true, 0), "explicit discontinuity must break");
        CaptureQueue q(f, 4000);
        RunKey run{1, 1};
        int16_t words[4000];
        for (int i = 0; i < 4000; ++i)
            words[i] = static_cast<int16_t>(i);
        auto bytes = std::as_bytes(std::span(words));
        CapturedPacket a{run, {7, 16000, 0, 4000}, false, bytes}, b{run, {7, 16000, 4000, 7999}, true, {}};
        check(q.stage(a) && q.watermark() == 0, "stage is private");
        q.commit();
        check(q.stage(b), "stage silent");
        q.commit();
        check(!q.stage(a), "500 ms budget includes silent frames");
        check(q.pop(
                  [&](const auto &p) {
                      check(std::equal(bytes.begin(), bytes.end(), p.bytes.begin(), p.bytes.end()),
                            "bytes roundtrip");
                  },
                  {}),
              "packet pop");
        check(q.stage(a), "wraparound");
        q.commit();
        q.pop([](const auto &p) { check(p.silent && p.bytes.empty(), "silent pointer"); }, {});
        q.pop(
            [&](const auto &p) {
                check(std::equal(bytes.begin(), bytes.end(), p.bytes.begin(), p.bytes.end()),
                      "wrapped bytes");
            },
            {});
        check(q.stageIdle(run), "idle stage");
        q.commit();
        bool idle = false;
        q.pop({}, [&](RunKey) { idle = true; });
        check(idle && q.watermark() == 4 && q.consumed() == 4 && !q.pop({}, {}),
              "ordered idle and final watermark");
        for (int i = 0; i < 256; ++i) {
            check(q.stageIdle(run), "descriptor allocation");
            q.commit();
        }
        check(!q.stageIdle(run), "descriptor cap");
    } catch (std::exception &e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
