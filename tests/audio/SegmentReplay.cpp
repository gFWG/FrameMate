#include "audio/Segmenter.h"
#include "core/SessionController.h"
#include <algorithm>
#include <cmath>
#include <ggml.h>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>

using namespace myasr::audio;
using namespace myasr::core;
using u64 = uint64_t;
void check(bool pass, const char *why) {
    if (!pass)
        throw std::runtime_error(why);
}
struct Fixture : VadDetector {
    std::function<float(size_t)> prob = [](size_t) { return 1.f; };
    size_t windows{}, resets{};
    std::vector<float> detect(std::span<const float> values) override {
        check(values.size() % 512 == 0, "integral input windows");
        std::vector<float> out(values.size() / 512);
        for (auto &p : out)
            p = prob(windows++);
        return out;
    }
    void reset() override { ++resets; }
};
struct Replay {
    PrepareProcessor cfg;
    Fixture *fixture{};
    std::vector<Open> opens;
    std::vector<Segment> segments;
    std::vector<Cut> cuts;
    std::vector<std::byte> expected, received;
    u64 pos16{}, pos24{}, anchor{}, origin16{}, origin24{};
    bool active = true;
    Segmenter segmenter;
    Replay(Route route, bool vad, int ms)
        : cfg{{2, 3}, {1, 44100, 1, SampleEncoding::Float, 32, 32, 0, 4}, {vad, ms}, route, "ja"},
          segmenter(cfg, detector(vad),
                    {[this](Open o) {
                         if (active)
                             opens.push_back(o);
                         return active;
                     },
                     [this](Segment s) {
                         check(opens.back().turn == s.turn, "Open before segment");
                         if (active)
                             segments.push_back(std::move(s));
                     },
                     [this](Audio24 a) {
                         if (!active)
                             return;
                         check(a.begin24 == received.size() / 2, "ordered continuous relay");
                         auto end = a.begin24 + a.pcm16le->size() / 2;
                         check(a.source.beginFrame == anchor + (a.begin24 - origin24) * 44100 / 24000 &&
                                   a.source.endFrame == anchor + (end - origin24) * 44100 / 24000,
                               "absolute source mapping");
                         received.insert(received.end(), a.pcm16le->begin(), a.pcm16le->end());
                     },
                     [this](Cut c) {
                         if (active) {
                             check(c.end24 == received.size() / 2, "no block crosses Cut");
                             cuts.push_back(c);
                         }
                     }}) {}
    std::unique_ptr<VadDetector> detector(bool enabled) {
        if (!enabled)
            return {};
        auto f = std::make_unique<Fixture>();
        fixture = f.get();
        return f;
    }
    SourceSpan span(u64 first, u64 end, int rate, u64 origin) {
        return {1, 44100, anchor + (first - origin) * 44100 / rate, anchor + (end - origin) * 44100 / rate};
    }
    void mono(size_t n, float sample = 1.f) {
        segmenter.push(Block16{cfg.run,
                               span(pos16, pos16 + n, 16000, origin16),
                               pos16,
                               std::make_shared<const std::vector<float>>(n, sample),
                               {anchor, origin16}});
        pos16 += n;
    }
    void pcm(size_t n, bool zero = false) {
        auto v = std::make_shared<std::vector<std::byte>>(n * 2);
        for (size_t i = 0; i < v->size(); ++i) {
            auto offset = expected.size();
            (*v)[i] =
                zero || offset % 61513 < 4501 ? std::byte{} : std::byte((offset * 97 + offset / 13) % 256);
            expected.push_back((*v)[i]);
        }
        segmenter.push(
            Audio24{cfg.run, span(pos24, pos24 + n, 24000, origin24), pos24, v, {anchor, origin24}});
        pos24 += n;
    }
    void seal(CutReason r = CutReason::Idle) {
        segmenter.seal(r);
        origin16 = pos16;
        origin24 = pos24;
        anchor += 9000000;
    }
};
void segmentCases() {
    Replay r(Route::Local, true, 300);
    for (auto n : {0, 1, 1, 2}) {
        r.mono(341);
        check(r.fixture->windows == n, "4 x 341 accumulation");
    }
    r.seal();
    check(r.segments.size() == 1 && r.segments[0].end16 == 1364, "real tail");
    r.seal();
    check(r.segments.size() == 1, "idle once");
    Replay s(Route::CloudFile, true, 300);
    s.fixture->prob = [](size_t i) { return i >= 2 && i < 12 ? .1f : .8f; };
    s.mono(14 * 512);
    s.seal();
    check(s.segments.size() == 2 && s.segments[0].end16 == 12 * 512 && s.segments[1].begin16 == 12 * 512,
          "no overlapping pre-roll");
    Replay f(Route::Local, false, 1000);
    f.mono(16000, 0.f);
    f.mono(32067);
    f.seal();
    check(f.segments.size() == 3 && f.opens[0].turn.seq == 1 && f.segments[0].begin16 == 16000 &&
              f.segments[2].end16 == 48067,
          "fixed silence skip and large block");
    Replay l(Route::Local, true, 300);
    l.mono(65 * 16000);
    l.seal(CutReason::Drain);
    u64 end = 0;
    for (auto &seg : l.segments) {
        check(seg.begin16 == end && seg.end16 - seg.begin16 <= 480000, "30s local bound");
        end = seg.end16;
    }
    check(l.segments.size() == 3 && end == 65 * 16000, "65s continuity");
    Replay lock(Route::Local, true, 300);
    lock.mono(1100);
    lock.fixture->prob = [&](size_t) {
        lock.active = false;
        return .8f;
    };
    lock.seal(CutReason::Drain);
    check(lock.opens.empty() && lock.segments.empty(), "revoke during seal");
}
void realtime(bool vad, bool zero) {
    Replay r(Route::CloudRealtime, vad, vad ? 300 : 1000);
    if (vad)
        r.fixture->prob = [=](size_t n) { return zero || n % 143 < 22 ? .1f : .9f; };
    for (size_t i = 0; i < 3125; ++i) {
        r.pcm(240, zero);
        if (vad)
            r.mono(160);
    }
    r.seal();
    auto cuts = r.cuts.size();
    r.seal();
    check(cuts && r.cuts.size() == cuts, "realtime idle once");
    if (zero && vad)
        check(r.cuts.front().end24 == 720000, "30s leading digital silence limit");
    r.pcm(1537);
    if (vad)
        r.mono(1025);
    r.seal(CutReason::Drain);
    check(r.received == r.expected && r.cuts.back().end24 == r.pos24, "independent byte replay");
}
void nearLimitAndEvidence() {
    Replay r(Route::Local, true, 300);
    r.fixture->prob = [](size_t i) { return i == 924 || i == 930 ? .2f : .7f; };
    r.mono(480000 + 1857);
    r.seal();
    check(r.segments.size() == 2 && r.segments[0].end16 == 931 * 512 && r.segments[1].begin16 == 931 * 512,
          "latest buffered low window");
    check(r.segments[1].evidence->begin16 == 931 * 512 && r.segments[1].end16 == 481857, "suffix evidence");
    check(r.fixture->resets == 2, "logical cuts preserve LSTM");
    Replay trailing(Route::Local, true, 2000);
    trailing.fixture->prob = [](size_t i) { return i >= 933 ? .1f : .8f; };
    trailing.mono(481037);
    trailing.seal();
    check(trailing.segments.size() == 1 && trailing.segments.front().evidence,
          "forced split must not allocate a trailing silence-only segment");
    Replay mix(Route::Local, true, 100);
    mix.fixture->prob = [](size_t i) {
        if (i == 12 || i == 13 || i == 16)
            return .5f;
        if (i < 12 || i == 14 || i == 17 || i >= 21)
            return .2f;
        return .4f;
    };
    mix.mono(22 * 512);
    mix.seal();
    check(mix.segments.size() == 1 && mix.segments[0].begin16 == 12 * 512 - 4800 &&
              mix.segments[0].end16 == 22 * 512 && mix.segments[0].evidence &&
              mix.segments[0].evidence->end16 == 17 * 512,
          "hysteresis, exact pre-roll and evidence");
    Replay corrupt(Route::Local, true, 100);
    corrupt.fixture->prob = [](size_t i) {
        if (i == 20)
            return std::numeric_limits<float>::quiet_NaN();
        return i < 2 ? .8f : .2f;
    };
    bool rejected = false;
    try {
        corrupt.mono(21 * 512);
    } catch (const std::runtime_error &) {
        rejected = true;
    }
    check(rejected && corrupt.opens.empty(), "invalid batch rejected before first turn");
}
void localPartialWindowAtLimit() {
    Replay r(Route::Local, true, 300);
    r.fixture->prob = [](size_t i) { return i == 930 || i == 937 ? .2f : .8f; };
    r.mono(480000);
    r.seal();
    check(r.segments.size() == 2 && r.segments[0].end16 == 476672 &&
              r.segments[1].begin16 == 476672 && r.segments[1].end16 == 480000 &&
              r.segments[1].samples->size() == 3328 && r.segments[1].evidence &&
              r.segments[1].evidence->end16 == 937 * 512,
          "partial low window displaced full low window at local limit");
}
void realtimeUnpairedTailAtLimit() {
    for (size_t tail : {384, 385}) {
        Replay r(Route::CloudRealtime, true, 300);
        r.fixture->prob = [](size_t) { return .2f; };
        for (size_t i = 0; i < 937; ++i) {
            r.pcm(768);
            r.mono(512);
        }
        r.pcm(tail);
        r.seal();
        r.seal();
        check(r.received == r.expected && r.cuts.size() == (tail == 384 ? 1 : 2) &&
                  r.cuts[0].end24 == 720000 && r.cuts[0].reason == CutReason::Limit,
              "unpaired PCM tail crossed realtime limit or created an empty cut");
        if (tail == 385)
            check(r.cuts[1].end24 == 720001 && r.cuts[1].reason == CutReason::Idle,
                  "missing one-sample realtime idle tail");
    }
}
void skewBudget() {
    Replay detectorAhead(Route::CloudRealtime, true, 300);
    bool failed = false;
    try {
        detectorAhead.mono(8001);
    } catch (const std::runtime_error &) {
        failed = true;
    }
    check(failed, "500 ms detector lead includes incomplete windows");
    Replay audioAhead(Route::CloudRealtime, true, 300);
    failed = false;
    try {
        audioAhead.pcm(12001);
    } catch (const std::runtime_error &) {
        failed = true;
    }
    check(failed && audioAhead.received.empty(), "500 ms relay skew cannot release unclassified audio");
}
void engineError() {
    installWhisperLogHook();
    ggml_log_callback callback = nullptr;
    void *user = nullptr;
    ggml_log_get(&callback, &user);
    check(!checkedVadCall([&] {
        callback(GGML_LOG_LEVEL_ERROR, "synthetic error", user);
        return true;
    }),
          "logged error overrides successful library return");
    check(checkedVadCall([&] {
              std::thread other([&] { callback(GGML_LOG_LEVEL_ERROR, "other worker", user); });
              other.join();
              return true;
          }),
          "errors scoped to synchronous detector thread");
}
void lockDuringDelivery() {
    bool lockOnOpen = false;
    SessionController session(std::chrono::steady_clock::now, [&] {
        if (lockOnOpen)
            session.dispatch(DesktopAvailable{false});
    });
    SessionSettings settings;
    settings.localSegmentation.vadEnabled = false;
    session.dispatch(SettingsLoaded{settings});
    session.dispatch(DesktopAvailable{true});
    auto run = *session.snapshot().run;
    EndpointFormat format{1, 16000, 1, SampleEncoding::Float, 32, 32, 0, 4};
    session.dispatch(EndpointReady{run, format});
    session.dispatch(ProcessorReady{run});
    session.dispatch(RouteReady{run});
    session.dispatch(Started{run});
    size_t deliveries = 0;
    auto cb = segmentationCallbacks(session.inbox(), {}, [&](Segment) { ++deliveries; }, {}, {}, {});
    cb.prepare({run, format, {false, 6000}, Route::Local, "ja"});
    cb.output(Block16{
        run, {1, 16000, 100, 215}, 0, std::make_shared<const std::vector<float>>(115, .4f), {100, 0}});
    settings.language = "en";
    session.dispatch(SettingsCommitted{1, 1, settings});
    lockOnOpen = true;
    cb.seal(run, CutReason::Drain);
    check(!deliveries && session.snapshot().phase == Phase::Paused,
          "lock wins between Open and tail enqueue");
    cb.release(run);
}
int main(int argc, char **argv) {
    try {
        localPartialWindowAtLimit();
        realtimeUnpairedTailAtLimit();
        skewBudget();
        engineError();
        nearLimitAndEvidence();
        lockDuringDelivery();
        segmentCases();
        for (auto v : {true, false})
            for (auto z : {true, false})
                realtime(v, z);
        if (argc > 1) {
            auto vad = makeSileroVad(argv[1]);
            std::vector<float> input(12 * 512);
            for (size_t i = 0; i < input.size(); ++i)
                input[i] = .4f * std::sin(i * .061f);
            vad->reset();
            auto full = vad->detect(input);
            vad->reset();
            float maxDifference = 0;
            size_t offset = 0;
            for (auto n : {3, 4, 5}) {
                auto part = vad->detect(std::span(input).subspan(offset * 512, n * 512));
                for (float p : part) {
                    maxDifference = std::max(maxDifference, std::abs(p - full.at(offset++)));
                }
            }
            check(offset == 12, "12 finite probabilities");
            vad->reset();
            for (size_t i = 0; i < full.size(); ++i) {
                auto part = vad->detect(std::span(input).subspan(i * 512, 512));
                maxDifference = std::max(maxDifference, std::abs(part.at(0) - full.at(i)));
            }
            check(maxDifference <= 1e-5f, "native recurrent state");
            std::cout << "Silero probability max difference " << maxDifference << '\n';
        }
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
