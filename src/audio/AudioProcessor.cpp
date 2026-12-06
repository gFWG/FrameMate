#include "audio/AudioTypes.h"
#include "audio/MfResampler.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <stdexcept>
namespace myasr::audio {
namespace {
using u64 = uint64_t;
u64 scale(u64 n, uint32_t a, uint32_t b) { return (n / b) * a + (n % b) * a / b; }
float readSample(const std::byte *src, const EndpointFormat &f) {
    if (f.encoding == SampleEncoding::Float) {
        double v;
        if (f.containerBits == 32) {
            float value;
            std::memcpy(&value, src, 4);
            v = value;
        } else
            std::memcpy(&v, src, 8);
        return std::isfinite(v) ? static_cast<float>(std::clamp(v, -1., 1.)) : 0.f;
    }
    if (f.containerBits == 8)
        return (int(std::to_integer<unsigned>(*src)) - 128) / 128.f;
    uint32_t bits = 0;
    std::memcpy(&bits, src, f.containerBits / 8);
    auto value = std::bit_cast<int32_t>(bits << (32 - f.containerBits)) >> (32 - f.validBits);
    return std::ldexp(static_cast<float>(value), 1 - f.validBits);
}
} // namespace
bool validFormat(const EndpointFormat &f) {
    if (!f.channels || !f.sampleRate || f.sampleRate > UINT32_MAX / 4 ||
        f.blockAlign != uint32_t(f.channels) * (f.containerBits / 8))
        return false;
    if (f.encoding == SampleEncoding::Float)
        return (f.containerBits == 32 || f.containerBits == 64) && f.validBits == f.containerBits;
    if (f.encoding == SampleEncoding::UnsignedPcm)
        return f.validBits == 8 && f.containerBits == 8;
    return (f.containerBits == 16 || f.containerBits == 24 || f.containerBits == 32) && f.validBits > 0 &&
           f.validBits <= f.containerBits;
}
std::vector<float> downmix(const EndpointFormat &f, const CapturedPacket &p) {
    if (!validFormat(f) || p.source.epoch != f.epoch || p.source.sampleRate != f.sampleRate ||
        p.source.endFrame < p.source.beginFrame)
        throw std::invalid_argument("invalid capture format or span");
    const auto frames = p.source.endFrame - p.source.beginFrame;
    if (frames > SIZE_MAX / f.blockAlign || (!p.silent && p.bytes.size() != frames * f.blockAlign))
        throw std::invalid_argument("invalid capture payload length");
    std::vector<float> out(frames);
    if (p.silent || !frames)
        return out;
    std::vector<double> weights(f.channels, 1.);
    if (f.channels != 2 && std::popcount(f.channelMask) == f.channels) {
        unsigned index = 0;
        for (auto mask = f.channelMask; mask; mask &= mask - 1) {
            auto bit = std::countr_zero(mask);
            weights[index++] = bit == 3 ? 0. : bit == 2 ? 1. : bit < 2 ? 0.707 : 0.5;
        }
    }
    double sum = 0;
    for (auto w : weights)
        sum += w;
    if (!sum)
        return out;
    for (auto &w : weights)
        w /= sum;
    auto data = p.bytes.data();
    for (auto &sample : out) {
        double v = 0;
        for (auto w : weights) {
            v += w * readSample(data, f);
            data += f.containerBits / 8;
        }
        sample = static_cast<float>(v);
    }
    return out;
}
int16_t quantize(float x) {
    if (!std::isfinite(x))
        x = 0;
    return static_cast<int16_t>(std::clamp(std::lround(std::clamp(x, -1.f, 1.f) * 32768.f), -32768L, 32767L));
}
struct AudioProcessor::Impl {
    struct Branch {
        uint32_t rate;
        u64 total{}, origin{};
        std::unique_ptr<MfResampler> filter;
        std::vector<float> pending;
    };
    PrepareProcessor config;
    Output output;
    MfRuntime runtime;
    std::vector<Branch> branches;
    std::deque<SourceSpan> anchors;
    u64 first{}, end{};
    Impl(PrepareProcessor c, Output o) : config(std::move(c)), output(std::move(o)) {
        if (!validFormat(config.format))
            throw std::invalid_argument("unsupported endpoint format");
        if (config.route != Route::CloudRealtime || config.segmentation.vadEnabled)
            branches.push_back({16000});
        if (config.route == Route::CloudRealtime)
            branches.push_back({24000});
        resetFilters();
    }
    void resetFilters() {
        for (auto &b : branches) {
            b.origin = b.total;
            b.pending.clear();
            if (b.rate != config.format.sampleRate)
                b.filter = std::make_unique<MfResampler>(runtime, config.format.sampleRate, b.rate);
        }
    }
    std::optional<SourceTime> timeAt(u64 frame) const {
        // At a shared boundary the later packet supplies the measured start timestamp.
        for (auto it = anchors.rbegin(); it != anchors.rend(); ++it) {
            const auto &a = *it;
            if (frame < a.beginFrame || frame > a.endFrame)
                continue;
            if (frame == a.endFrame)
                return a.endTime;
            if (!a.beginTime)
                return {};
            return SourceTime{a.beginTime->qpc100ns +
                                  static_cast<int64_t>(scale(frame - a.beginFrame, 10000000, a.sampleRate)),
                              a.beginTime->estimated || frame != a.beginFrame};
        }
        return {};
    }
    u64 mapped(const Branch &b) const {
        return first + scale(b.total - b.origin, config.format.sampleRate, b.rate);
    }
    void deliver(Branch &b, bool final) {
        const auto hz = config.format.sampleRate;
        const auto maxCount = scale(end - first, b.rate, hz) + (((end - first) % hz) * b.rate % hz != 0);
        // Keep the final sample until the real cutoff is known (fractional rate conversion).
        const auto eligible = final ? maxCount : (maxCount ? maxCount - 1 : 0);
        auto n = std::min<u64>(b.pending.size(), eligible - (b.total - b.origin));
        if (!n)
            return;
        const auto start = mapped(b), begin = b.total;
        b.total += n;
        const auto stop = final ? end : std::min(mapped(b), end);
        SourceSpan span{config.format.epoch, hz, start, stop, timeAt(start), timeAt(stop)};
        if (b.rate == 16000)
            output(
                Block16{config.run,
                        span,
                        begin,
                        std::make_shared<const std::vector<float>>(b.pending.begin(), b.pending.begin() + n),
                        {first, b.origin}});
        else {
            auto bytes = std::make_shared<std::vector<std::byte>>(n * 2);
            for (size_t i = 0; i < n; ++i) {
                auto v = quantize(b.pending[i]);
                std::memcpy(bytes->data() + 2 * i, &v, 2);
            }
            output(Audio24{config.run, span, begin, std::move(bytes), {first, b.origin}});
        }
        b.pending.erase(b.pending.begin(), b.pending.begin() + n);
    }
};
AudioProcessor::AudioProcessor(PrepareProcessor c, Output o)
    : impl_(std::make_unique<Impl>(std::move(c), std::move(o))) {}
AudioProcessor::~AudioProcessor() = default;
void AudioProcessor::push(const CapturedPacket &packet) {
    auto &p = *impl_;
    if (packet.run != p.config.run || (!p.anchors.empty() && packet.source.beginFrame != p.end))
        throw std::invalid_argument("discontinuous captured packet");
    auto mono = downmix(p.config.format, packet);
    if (mono.empty())
        return;
    if (p.anchors.empty())
        p.first = packet.source.beginFrame;
    p.anchors.push_back(packet.source);
    p.end = packet.source.endFrame;
    u64 earliest = p.end;
    for (auto &b : p.branches) {
        if (b.filter)
            b.filter->push(mono, b.pending);
        else
            b.pending.insert(b.pending.end(), mono.begin(), mono.end());
        p.deliver(b, false);
        earliest = std::min(earliest, p.mapped(b));
    }
    while (p.anchors.size() > 1 && p.anchors.front().endFrame <= earliest)
        p.anchors.pop_front();
}
void AudioProcessor::finishInterval() {
    auto &p = *impl_;
    if (p.anchors.empty())
        return;
    for (auto &b : p.branches) {
        if (b.filter)
            b.filter->drain(b.pending);
        p.deliver(b, true);
    }
    p.anchors.clear();
    p.resetFilters();
}
} // namespace myasr::audio
