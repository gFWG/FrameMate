#include "audio/CaptureQueue.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
namespace myasr::audio {
CaptureQueue::CaptureQueue(EndpointFormat f, uint32_t maxPacket) : format_(f), maxPacket_(maxPacket) {
    if (!validFormat(f))
        throw std::invalid_argument("invalid capture ring format");
    frameLimit_ = std::min<uint32_t>(f.sampleRate / 2, 4 * 1024 * 1024 / f.blockAlign);
    if (!maxPacket || maxPacket > frameLimit_)
        throw std::invalid_argument("endpoint exceeds capture ring capacity");
    pool_.resize(size_t(frameLimit_) * f.blockAlign);
    scratch_.resize(size_t(maxPacket) * f.blockAlign);
}
CaptureQueue::~CaptureQueue() {
    if(metrics_) metrics_->queue(QueueKind::Capture,0,0,{});
}
bool CaptureQueue::stage(const CapturedPacket &p) {
    const auto seq = watermark(), n = p.source.endFrame - p.source.beginFrame;
    if (n == 0 || n > maxPacket_ || seq - consumed() >= slots_.size() ||
        writeFrames_ - readFrames_.load(std::memory_order_acquire) + n > frameLimit_)
        return false;
    if (!p.silent) {
        const size_t bytes = size_t(n) * format_.blockAlign;
        if (p.bytes.size() != bytes)
            return false;
        const auto offset = size_t(writeFrames_ % frameLimit_) * format_.blockAlign;
        const auto head = std::min(bytes, pool_.size() - offset);
        std::memcpy(pool_.data() + offset, p.bytes.data(), head);
        if (bytes > head)
            std::memcpy(pool_.data(), p.bytes.data() + head, bytes - head);
    }
    slots_[seq % slots_.size()] = {p.run, p.source, p.silent, false, writeFrames_};
    return true;
}
bool CaptureQueue::stageIdle(RunKey run) {
    const auto seq = watermark();
    if (seq - consumed() >= slots_.size())
        return false;
    slots_[seq % slots_.size()] = {run, {}, false, true, writeFrames_};
    return true;
}
void CaptureQueue::commit() {
    const auto seq = watermark();
    const auto &s = slots_[seq % slots_.size()];
    writeFrames_ += s.span.endFrame - s.span.beginFrame;
    if(metrics_) {
        std::lock_guard lock(statsMutex_);
        times_[last_++ % times_.size()]=std::chrono::steady_clock::now();
        auto frames=s.span.endFrame-s.span.beginFrame;
        bytes_+=frames*format_.blockAlign;
        metrics_->input(frames);
        metrics_->queue(QueueKind::Capture,last_-first_,bytes_,times_[first_ % times_.size()]);
    }
    written_.store(seq + 1, std::memory_order_release);
}
bool CaptureQueue::pop(const std::function<void(const CapturedPacket &)> &packet,
                       const std::function<void(RunKey)> &idle) {
    const auto seq = consumed();
    if (seq == watermark())
        return false;
    const Slot slot = slots_[seq % slots_.size()];
    const auto frames = slot.span.endFrame - slot.span.beginFrame;
    const size_t bytes = slot.silent ? 0 : size_t(frames) * format_.blockAlign;
    if (bytes) {
        const auto offset = size_t(slot.first % frameLimit_) * format_.blockAlign;
        const auto head = std::min(bytes, pool_.size() - offset);
        std::memcpy(scratch_.data(), pool_.data() + offset, head);
        if (bytes > head)
            std::memcpy(scratch_.data() + head, pool_.data(), bytes - head);
    }
    if(metrics_) {
        std::lock_guard lock(statsMutex_);
        ++first_;
        bytes_-=frames*format_.blockAlign;
        metrics_->queue(QueueKind::Capture,last_-first_,bytes_,
                        first_==last_ ? std::nullopt : std::optional(times_[first_%times_.size()]));
    }
    readFrames_.store(slot.first + frames, std::memory_order_release);
    read_.store(seq + 1, std::memory_order_release);
    if (slot.idle)
        idle(slot.run);
    else
        packet({slot.run, slot.span, slot.silent, std::span(scratch_).first(bytes)});
    return true;
}
std::optional<SourceSpan> CaptureClock::locate(uint64_t frame, uint32_t count, uint64_t qpc, bool error,
                                               bool discontinuity, int64_t receipt) {
    if (!count || (next_ && discontinuity))
        return {};
    if (error)
        frame = next_ ? next_->frame : 0;
    if (next_ && (frame < next_->frame || (!idle_ && frame != next_->frame)))
        return {};
    if (frame > UINT64_MAX - count || (!error && qpc > INT64_MAX))
        return {};
    SourceTime start{error ? receipt : static_cast<int64_t>(qpc), error};
    if (error && anchor_ && !idle_) {
        auto n = frame - anchor_->frame;
        const auto ticks =
            n / format_.sampleRate * 10000000 + n % format_.sampleRate * 10000000 / format_.sampleRate;
        start.qpc100ns = anchor_->time->qpc100ns + static_cast<int64_t>(ticks);
    }
    if (!error || !anchor_ || idle_)
        anchor_ = SourcePosition{format_.epoch, format_.sampleRate, frame, start};
    idle_ = false;
    SourceTime stop{start.qpc100ns + static_cast<int64_t>(uint64_t(count) * 10000000 / format_.sampleRate),
                    true};
    next_ = SourcePosition{format_.epoch, format_.sampleRate, frame + count, stop};
    return SourceSpan{format_.epoch, format_.sampleRate, frame, frame + count, start, stop};
}
} // namespace myasr::audio
