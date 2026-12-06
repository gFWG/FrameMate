#include <array>
#include "audio/AudioTypes.h"
#include <cmath>
#include <cstdio>
#include <stdexcept>
using namespace myasr::audio;
void require(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}
void verifyShortIntervals() {
    RunKey run{1, 1};
    EndpointFormat f{7, 44100, 1, SampleEncoding::Float, 32, 32, 4, 4};
    uint64_t total = 0, first = 9000, stop = first;
    AudioProcessor processor({run, f, {false, 6000}, Route::CloudRealtime, "ja"}, [&](Processed p) {
        const auto &b = std::get<Audio24>(p);
        require(b.begin24 == total && b.source.beginFrame == stop, "continuous output and source positions");
        require(b.origin.sourceFrame == first && b.origin.targetSample <= total, "source origin after idle");
        total += b.pcm16le->size() / 2;
        stop = b.source.endFrame;
    });
    for (unsigned frames : {101u, 1u, 2u, 3u, 503u}) {
        auto before = total;
        stop = first;
        processor.push({run, {7, 44100, first, first + frames}, true, {}});
        processor.finishInterval();
        std::printf("fractional interval %u frames, %llu output, source end %llu\n", frames, total - before,
                    stop);
        require(stop == first + frames, "drain covers source tail");
        require(std::abs(double(total - before) - frames * 24000. / 44100) <= 1, "fractional output count");
        first += 50000;
    }
    auto past = total;
    processor.finishInterval();
    require(total == past, "no packet produces no samples");
    bool rejected = false;
    try {
        processor.push({run, {8, 44100, 10, 20}, true, {}});
    } catch (const std::invalid_argument &) {
        rejected = true;
    }
    require(rejected, "endpoint change requires a new processor");
}
void verifyEncodings() {
    EndpointFormat f{2, 16000, 1, SampleEncoding::SignedPcm, 32, 24, 4, 4};
    auto decode = [&](auto values) {
        return downmix(f, {{1, 1}, {2, 16000, 0, 1}, false, std::as_bytes(std::span(values))}).at(0);
    };
    require(decode(std::array<uint32_t, 1>{0x800000ff}) == -1.f,
            "24-bit left aligned negative in 32-bit container");
    f.containerBits = 24;
    f.blockAlign = 3;
    require(decode(std::array<uint8_t, 3>{0, 0, 0xc0}) == -0.5f, "packed PCM24 sign");
    f.encoding = SampleEncoding::UnsignedPcm;
    f.validBits = f.containerBits = 8;
    f.blockAlign = 1;
    require(decode(std::array<uint8_t, 1>{0}) == -1 && decode(std::array<uint8_t, 1>{128}) == 0,
            "unsigned PCM8");
    f.encoding = SampleEncoding::Float;
    f.validBits = f.containerBits = 64;
    f.blockAlign = 8;
    require(decode(std::array<double, 1>{INFINITY}) == 0 && decode(std::array<double, 1>{2}) == 1,
            "float64 limits");
    f.channels = 2;
    f.blockAlign = 16;
    f.channelMask = 3;
    require(decode(std::array<double, 2>{1, -1}) == 0, "stereo antiphase");
    f.blockAlign = 8;
    require(!validFormat(f), "reject malformed block alignment");
}
void recoveredAnchor() {
    RunKey run{3, 1};
    EndpointFormat format{2, 16000, 1, SampleEncoding::Float, 32, 32, 4, 4};
    std::vector<SourceSpan> spans;
    AudioProcessor p({run, format, {false, 6000}, Route::Local, "ja"},
                     [&](Processed result) { spans.push_back(std::get<Block16>(result).source); });
    p.push({run, {2, 16000, 0, 2, SourceTime{1000, true}, SourceTime{2250, true}}, true, {}});
    p.push({run, {2, 16000, 2, 3, SourceTime{1900, false}, SourceTime{2525, true}}, true, {}});
    p.finishInterval();
    require(spans.size() == 3 && spans[1].endFrame == 2 && spans[2].beginFrame == 2 &&
                spans[1].endTime == SourceTime{1900, false} && spans[2].beginTime == spans[1].endTime,
            "a shared boundary uses the recovered trusted timestamp on both spans");
}
int main() {
    try {
        recoveredAnchor();
        verifyShortIntervals();
        verifyEncodings();
        EndpointFormat format{1, 48000, 6, SampleEncoding::Float, 32, 32, 0x3f, 24};
        require(validFormat(format), "5.1 float must be supported");
        float channels[6]{};
        channels[2] = 1;
        CapturedPacket packet{{1, 1}, {1, 48000, 20, 21}, false, std::as_bytes(std::span(channels))};
        require(downmix(format, packet).at(0) > 0.2f, "center must contribute");
        channels[2] = 0;
        channels[3] = 1;
        require(downmix(format, packet).at(0) == 0, "LFE must be excluded");
        packet.silent = true;
        packet.bytes = {};
        require(downmix(format, packet) == std::vector<float>{0}, "silent flag preserves real frame");
        require(quantize(1) == 32767 && quantize(-1) == -32768, "PCM16 range");
    } catch (const std::exception &e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
