#include "audio/Segmenter.h"
#include <algorithm>
#include <deque>
#include <stdexcept>

namespace myasr::audio {
namespace {
using u64 = uint64_t;
constexpr u64 preRoll = 4800, max16 = 30 * 16000, max24 = 30 * 24000;
constexpr float startProbability = .50f, endProbability = .35f;

u64 scale(u64 n, u64 a, u64 b) { return n / b * a + n % b * a / b; }
SourcePosition boundary(const SourceSpan &s, SampleOrigin origin, u64 sample, u64 blockBegin, u64 blockEnd,
                        u64 rate) {
    const auto f =
        sample == blockEnd ? s.endFrame
        : sample == blockBegin
            ? s.beginFrame
            : std::clamp(origin.sourceFrame + scale(sample - origin.targetSample, s.sampleRate, rate),
                         s.beginFrame, s.endFrame);
    auto time = s.beginTime;
    if (f == s.endFrame)
        time = s.endTime;
    else if (f != s.beginFrame && time) {
        time->qpc100ns += static_cast<int64_t>(scale(f - s.beginFrame, 10000000, s.sampleRate));
        time->estimated = true;
    }
    return {s.epoch, s.sampleRate, f, time};
}
SourceSpan spanBetween(SourcePosition a, SourcePosition b) {
    return {a.epoch, a.sampleRate, a.frame, b.frame, a.time, b.time};
}
struct BranchGap : std::runtime_error {
    BranchGap() : std::runtime_error("audio branch skew") {}
};
} // namespace
struct Segmenter::Impl {
    PrepareProcessor cfg;
    std::unique_ptr<VadDetector> detector;
    SegmentOutput output;
    bool realtime, dirty{};
    u64 end16{}, end24{}, origin16{}, origin24{}, seq{}, floor16{};
    // The first block may have a prefix below floor16. Release complete blocks
    // immediately and use the original block anchors for interior cuts.
    std::deque<Block16> wave;
    std::vector<float> pending;
    u64 detected{};
    std::optional<u64> candidate, start, silence, lastLow;
    std::deque<SpeechEvidence> evidence;
    std::deque<Audio24> relay;
    std::deque<Cut> cuts;
    u64 sent{}, planned{}, lastCut{}, watermark{};
    Impl(PrepareProcessor c, std::unique_ptr<VadDetector> d, SegmentOutput o)
        : cfg(std::move(c)), detector(std::move(d)), output(std::move(o)),
          realtime(cfg.route == Route::CloudRealtime) {
        const bool vad = cfg.segmentation.vadEnabled;
        const int ms = cfg.segmentation.intervalMs;
        if (vad != bool(detector) || (vad ? ms < 100 || ms > 2000 : ms < 1000 || ms > 10000))
            throw std::invalid_argument("invalid segmentation settings");
        if (detector)
            detector->reset();
    }
    void discard(u64 until) {
        floor16 = until;
        while (!wave.empty() && wave.front().begin16 + wave.front().samples->size() <= until)
            wave.pop_front();
    }
    void emitSegment(u64 begin, u64 end) {
        if (begin >= end)
            return;
        auto samples = std::make_shared<std::vector<float>>();
        samples->reserve(end - begin);
        SourcePosition first{}, last{};
        for (auto &b : wave) {
            auto stop = b.begin16 + b.samples->size();
            auto lo = std::max(begin, b.begin16), hi = std::min(end, stop);
            if (hi <= lo)
                continue;
            if (samples->empty())
                first = boundary(b.source, b.origin, lo, b.begin16, stop, 16000);
            samples->insert(samples->end(), b.samples->begin() + (lo - b.begin16),
                            b.samples->begin() + (hi - b.begin16));
            last = boundary(b.source, b.origin, hi, b.begin16, stop, 16000);
            if (hi == end)
                break;
        }
        if (samples->size() != end - begin)
            throw std::logic_error("missing segment samples");
        if (!detector && std::all_of(samples->begin(), samples->end(), [](float s) { return s == 0; }))
            return;
        std::optional<SpeechEvidence> speech;
        for (auto e : evidence) {
            auto lo = std::max(begin, e.begin16), hi = std::min(end, e.end16);
            if (lo < hi) {
                if (!speech)
                    speech = SpeechEvidence{lo, hi};
                else
                    speech->end16 = hi;
            }
        }
        if (detector && !speech)
            return;
        TurnKey key{cfg.run, ++seq};
        if (output.open({key, first, cfg.language}))
            output.segment({key, spanBetween(first, last), begin, end, std::move(samples), speech});
    }
    void resetSpeech() {
        candidate.reset();
        start.reset();
        silence.reset();
        lastLow.reset();
        evidence.clear();
    }
    // New cuts are always at or beyond the detection watermark. An earlier
    // local low window can be chosen only for already-buffered file segments.
    void plan(u64 end, CutReason reason) {
        if (end <= planned)
            return;
        cuts.push_back({cfg.run, end, reason});
        planned = end;
    }
    void planRealtimeLimits(u64 end) {
        while (end >= planned && end - planned >= max24)
            plan(planned + max24, CutReason::Limit);
    }
    void probability(u64 begin, u64 end, float p, bool finalPartial) {
        const bool high = p >= startProbability, low = p < endProbability;
        if (!start) {
            if (high && candidate) {
                start = std::max(floor16, *candidate > preRoll ? *candidate - preRoll : 0);
                evidence.push_back({*candidate, end});
                candidate.reset();
            } else if (high)
                candidate = begin;
            else
                candidate.reset();
        } else if (high || (!silence && !low)) {
            evidence.push_back({begin, end});
            silence.reset();
        }
        if (start && low) {
            if (!silence)
                silence = begin;
        }
        auto natural = start && silence && low && end - *silence >= u64(cfg.segmentation.intervalMs) * 16;
        if (realtime) {
            const auto point = finalPartial ? end24 : origin24 + scale(end - origin16, 3, 2);
            planRealtimeLimits(point);
            if (natural)
                plan(point, CutReason::Silence);
            else if (low && point - planned >= max24 - 12000 && start)
                plan(point, CutReason::Limit);
            watermark = point;
            // Realtime needs the hysteresis state but retains no local waveform
            // or per-window evidence after the commit decision.
            evidence.clear();
        } else if (start) {
            const auto limit = *start + max16;
            if (low && !finalPartial && end <= limit)
                lastLow = end;
            if (end >= limit) {
                auto cut = lastLow && *lastLow >= limit - 8000 ? *lastLow : limit;
                emitSegment(*start, cut);
                discard(cut);
                start = cut;
                while (!evidence.empty() && evidence.front().end16 <= cut)
                    evidence.pop_front();
                lastLow.reset();
                if (silence)
                    silence = std::max(*silence, cut);
            }
            if (natural)
                emitSegment(*start, end);
        }
        if (natural) {
            resetSpeech();
            discard(end);
        } else if (!start) {
            const auto keep = candidate.value_or(end);
            discard(std::max(floor16, keep > preRoll ? keep - preRoll : 0));
        }
    }
    void analyze(std::span<const float> batch, u64 realEnd, bool padded = false) {
        auto probs = detector->detect(batch);
        if (probs.size() != batch.size() / vadWindow ||
            !std::all_of(probs.begin(), probs.end(), [](float p) { return p >= 0 && p <= 1; }))
            throw std::runtime_error("invalid probability batch");
        for (float p : probs) {
            auto stop = std::min(realEnd, detected + vadWindow);
            probability(detected, stop, p, padded);
            detected = stop;
        }
    }
    void mono(Block16 b) {
        if (b.begin16 != end16 || (realtime && !detector))
            throw BranchGap{};
        if (b.samples->empty())
            return;
        dirty = true;
        end16 += b.samples->size();
        if (realtime && origin24 + scale(end16 - origin16, 3, 2) > end24 + 12000)
            throw BranchGap{};
        if (!realtime)
            wave.push_back(b);
        if (!detector) {
            const u64 step = u64(cfg.segmentation.intervalMs) * 16;
            while (end16 - floor16 >= step) {
                auto stop = floor16 + step;
                emitSegment(floor16, stop);
                discard(stop);
            }
            return;
        }
        pending.insert(pending.end(), b.samples->begin(), b.samples->end());
        const size_t full = pending.size() / vadWindow * vadWindow;
        if (full) {
            analyze(std::span(pending).first(full), end16);
            pending.erase(pending.begin(), pending.begin() + full);
        }
        if (realtime)
            pump();
    }
    void pump() {
        const auto available = std::min(end24, watermark);
        while (sent < available) {
            auto &b = relay.front();
            const auto blockEnd = b.begin24 + b.pcm16le->size() / 2;
            u64 stop = std::min(blockEnd, available);
            if (!cuts.empty())
                stop = std::min(stop, cuts.front().end24);
            if (sent == b.begin24 && stop == blockEnd)
                output.audio(b);
            else {
                auto first = boundary(b.source, b.origin, sent, b.begin24, blockEnd, 24000);
                auto last = boundary(b.source, b.origin, stop, b.begin24, blockEnd, 24000);
                auto data = b.pcm16le->begin();
                auto sliced = std::make_shared<const std::vector<std::byte>>(data + 2 * (sent - b.begin24),
                                                                             data + 2 * (stop - b.begin24));
                output.audio({cfg.run, spanBetween(first, last), sent, std::move(sliced), b.origin});
            }
            sent = stop;
            if (sent == blockEnd)
                relay.pop_front();
            if (!cuts.empty() && sent == cuts.front().end24) {
                output.cut(cuts.front());
                cuts.pop_front();
                lastCut = sent;
            }
        }
    }
    void pcm(Audio24 b) {
        if (!realtime || b.begin24 != end24 || b.pcm16le->size() % 2)
            throw BranchGap{};
        if (b.pcm16le->empty())
            return;
        dirty = true;
        end24 += b.pcm16le->size() / 2;
        relay.push_back(std::move(b));
        if (!detector) {
            const u64 step = u64(cfg.segmentation.intervalMs) * 24;
            while (end24 - planned >= step)
                plan(planned + step, CutReason::Window);
            watermark = end24;
        }
        pump();
        if (end24 - sent > 12000)
            throw BranchGap{};
    }
    void seal(CutReason why) {
        if (!dirty)
            return;
        if (!pending.empty()) {
            pending.resize(vadWindow, 0);
            analyze(pending, end16, true);
            pending.clear();
        }
        if (realtime) {
            // The real PCM tail may extend past the last full detection window.
            planRealtimeLimits(end24);
            watermark = end24;
            pump();
            if (sent > lastCut) {
                output.cut({cfg.run, sent, why});
                lastCut = sent;
            }
            cuts.clear();
            planned = sent;
        } else if (!detector || start)
            emitSegment(start.value_or(floor16), end16);
        discard(end16);
        resetSpeech();
        if (detector)
            detector->reset();
        origin16 = end16;
        origin24 = end24;
        dirty = false;
    }
};
Segmenter::Segmenter(PrepareProcessor cfg, std::unique_ptr<VadDetector> vad, SegmentOutput out)
    : impl_(std::make_unique<Impl>(std::move(cfg), std::move(vad), std::move(out))) {}
Segmenter::~Segmenter() = default;
void Segmenter::push(Processed value) {
    std::visit(
        [&](auto b) {
            if (b.run != impl_->cfg.run)
                return;
            if constexpr (std::is_same_v<decltype(b), Block16>)
                impl_->mono(std::move(b));
            else
                impl_->pcm(std::move(b));
        },
        std::move(value));
}
void Segmenter::seal(CutReason reason) { impl_->seal(reason); }

AudioCallbacks segmentationCallbacks(ResultInbox &inbox, std::filesystem::path model,
                                     std::function<void(Segment)> segment, std::function<void(Audio24)> audio,
                                     std::function<void(Cut)> cut, std::function<void(EndOfInput)> end) {
    struct State {
        RunKey run{};
        std::unique_ptr<Segmenter> segmenter;
    };
    auto state = std::make_shared<State>();
    SegmentOutput sinks{
        [&inbox](Open open) { return inbox.publish(std::move(open)); },
        [&inbox, segment](Segment s) { inbox.initiateAudio(s.turn.run, [&] { segment(std::move(s)); }); },
        [&inbox, audio](Audio24 a) { inbox.initiateAudio(a.run, [&] { audio(std::move(a)); }); },
        [&inbox, cut](Cut c) { inbox.initiateAudio(c.run, [&] { cut(c); }); }};
    return {[state, model = std::move(model), sinks](const PrepareProcessor &cfg) {
                state->run = cfg.run;
                auto vad = cfg.segmentation.vadEnabled ? makeSileroVad(model) : nullptr;
                state->segmenter = std::make_unique<Segmenter>(cfg, std::move(vad), sinks);
            },
            [state, &inbox](Processed p) {
                try {
                    if (state->segmenter)
                        state->segmenter->push(std::move(p));
                } catch (const BranchGap &) {
                    state->segmenter.reset();
                    inbox.publish(StreamGap{state->run, {}, GapReason::InputDiscontinuity});
                }
            },
            [state](RunKey run, CutReason reason) {
                if (state->segmenter && state->run == run)
                    state->segmenter->seal(reason);
            },
            std::move(end),
            [state](RunKey run) {
                if (state->run == run)
                    state->segmenter.reset();
            }};
}
} // namespace myasr::audio
