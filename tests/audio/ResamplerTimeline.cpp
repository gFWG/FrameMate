#include "audio/AudioTypes.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <random>
using namespace myasr::audio;
static void check(bool ok, const char *what) {
    if (!ok)
        throw std::runtime_error(what);
}
struct Stats {
    uint64_t n{}, hash{1469598103934665603ull}, peakIndex{}, endFrame{};
    float peak{};
};
void replay(unsigned rate, unsigned split, Stats (&stats)[2]) {
    const RunKey run{4, 1};
    EndpointFormat fmt{1, rate, 1, SampleEncoding::Float, 32, 32, 4, 4};
    AudioProcessor processor({run, fmt, {true, 300}, Route::CloudRealtime, "ja"}, [&](Processed block) {
        std::visit(
            [&](const auto &b) {
                constexpr bool detection = std::is_same_v<std::decay_t<decltype(b)>, Block16>;
                auto &s = stats[detection ? 0 : 1];
                constexpr unsigned target = detection ? 16000 : 24000;
                check(b.source.beginFrame == s.endFrame, "source spans must join");
                check(b.source.beginFrame == s.n * rate / target, "cumulative mapping");
                const auto append = [&](float value) {
                    if (s.n < target && std::abs(value) > s.peak) {
                        s.peak = std::abs(value);
                        s.peakIndex = s.n;
                    }
                    s.hash = (s.hash ^ std::bit_cast<uint32_t>(value)) * 1099511628211ull;
                    ++s.n;
                };
                if constexpr (detection) {
                    check(b.begin16 == s.n, "16k origin");
                    for (auto v : *b.samples)
                        append(v);
                } else {
                    check(b.begin24 == s.n, "24k origin");
                    auto &pcm = *b.pcm16le;
                    for (size_t i = 0; i < pcm.size(); i += 2) {
                        int16_t v;
                        std::memcpy(&v, pcm.data() + i, 2);
                        append(v / 32768.f);
                    }
                }
                s.endFrame = b.source.endFrame;
                check(std::abs(double(s.endFrame) * target / rate - s.n) <= 1, "cumulative boundary error");
            },
            block);
    });
    std::mt19937 rng(179);
    std::vector<float> samples(2048);
    const uint64_t duration = uint64_t(rate) * 600;
    for (uint64_t at = 0; at < duration;) {
        auto size = std::min<uint64_t>(split ? split : 1 + rng() % 2048, duration - at);
        for (size_t i = 0; i < size; ++i) {
            auto frame = at + i;
            samples[i] =
                frame < rate ? (frame == rate / 2 ? 1.f : 0.f) : ((frame / (rate / 4)) % 2 ? 0.25f : -0.25f);
        }
        processor.push({run, {1, rate, at, at + size}, false, std::as_bytes(std::span(samples).first(size))});
        at += size;
    }
    processor.finishInterval();
    for (auto &s : stats) {
        unsigned target = &s == stats ? 16000 : 24000;
        std::printf("source %u target %u split %u peak %llu samples %llu end %llu\n", rate, target, split,
                    s.peakIndex, s.n, s.endFrame);
        check(s.n == uint64_t(target) * 600 && s.endFrame == duration, "true tail sample count");
        check(std::abs(int64_t(s.peakIndex) - target / 2) <= 1 && s.peak > 0.1f, "impulse alignment");
    }
}
void measureDelay(unsigned rate) {
    RunKey run{6, 1};
    EndpointFormat f{9, rate, 1, SampleEncoding::Float, 32, 32, 4, 4};
    unsigned received = 0;
    unsigned reached[2]{};
    AudioProcessor processor({run, f, {true, 300}, Route::CloudRealtime, "ja"}, [&](Processed b) {
        if (auto *d = std::get_if<Block16>(&b)) {
            if (!reached[0] && d->begin16 + d->samples->size() > 160)
                reached[0] = received;
        } else {
            auto &a = std::get<Audio24>(b);
            if (!reached[1] && a.begin24 + a.pcm16le->size() / 2 > 240)
                reached[1] = received;
        }
    });
    for (unsigned i = 0; i < rate / 20; ++i) {
        received = i + 1;
        float value = i == rate / 100 ? 1.f : 0.f;
        processor.push({run, {9, rate, i, i + 1}, false, std::as_bytes(std::span(&value, 1))});
    }
    for (unsigned branch = 0; branch < 2; ++branch) {
        check(reached[branch] >= rate / 100 + 1, "delivery must follow the source impulse");
        std::printf("%u to %u: impulse delivered after %u additional source frames\n", rate,
                    branch ? 24000 : 16000, reached[branch] - (rate / 100 + 1));
    }
}
int main() {
    try {
        for (unsigned rate : {44100u, 48000u}) {
            measureDelay(rate);
            Stats baseline[2];
            replay(rate, 480, baseline);
            for (unsigned n : {1024u, 0u}) {
                Stats s[2];
                replay(rate, n, s);
                check(s[0].hash == baseline[0].hash && s[1].hash == baseline[1].hash,
                      "split changes waveform");
            }
        }
    } catch (std::exception &e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
