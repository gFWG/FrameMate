#include "audio/WasapiCapture.h"
#include "audio/MfResampler.h"
#include "audio/WasapiEndpoint.h"
#include <QString>
#include <thread>
#include <utility>
namespace myasr::audio {
namespace {
using namespace native;
using namespace std::chrono_literals;
template <class T> class Mailbox {
  public:
    Event available;
    void post(T command) {
        {
            std::lock_guard lock(mutex_);
            queue_.push_back(std::move(command));
        }
        available.signal();
    }
    std::deque<T> take() {
        std::deque<T> batch;
        std::lock_guard lock(mutex_);
        batch.swap(queue_);
        return batch;
    }

  private:
    std::mutex mutex_;
    std::deque<T> queue_;
};
struct PrepareDsp {
    PrepareProcessor config;
    std::shared_ptr<CaptureQueue> queue;
};
using DspCommand = std::variant<PrepareDsp, CancelRun, CaptureEnd>;
using CaptureCommand = std::variant<PrepareEndpoint, PrepareProcessor, StartCapture, CutAndDrain, CancelRun>;
struct ProcessorState {
    std::optional<RunKey> run;
    std::unique_ptr<AudioProcessor> processor;
    std::shared_ptr<CaptureQueue> queue;
    std::optional<CaptureEnd> end;
};
struct CaptureState {
    std::optional<RunKey> run;
    std::unique_ptr<Monitor> monitor;
    std::optional<Identity> identity;
    std::unique_ptr<Endpoint> endpoint;
    EndpointEpoch epoch{};
    bool running{};
    std::optional<TimePoint> idleAt;
    SourcePosition lastCutoff{};
    void stop() {
        if (endpoint)
            endpoint->stop();
        running = false;
        idleAt.reset();
    }
};
} // namespace
struct WasapiCapture::Impl {
    ResultInbox &inbox;
    AudioCallbacks callbacks;
    Mailbox<CaptureCommand> cap;
    Mailbox<DspCommand> dsp;
    Event changed, audio, data;
    std::jthread processorThread, captureThread;
    Impl(ResultInbox &i, AudioCallbacks c)
        : inbox(i), callbacks(std::move(c)),
          processorThread([this](std::stop_token stop) { processorLoop(stop); }),
          captureThread([this](std::stop_token stop) { captureLoop(stop); }) {}
    ~Impl() {
        captureThread.request_stop();
        cap.available.signal();
        captureThread.join();
        processorThread.request_stop();
        dsp.available.signal();
        processorThread.join();
    }
    bool preparing(RunKey r) {
        return inbox.initiatePreparation(r, [] {});
    }
    bool active(RunKey r) {
        return inbox.initiateAudio(r, [] {});
    }
    void releaseProcessor(ProcessorState &s) {
        if (!s.run)
            return;
        auto run = *s.run;
        s.run.reset();
        try {
            if (callbacks.release)
                callbacks.release(run);
        } catch (...) {
            OutputDebugStringW(L"MyASR: audio release callback failed.\n");
        }
        s = {};
        inbox.post(Released{run, Owner::Processor});
    }
    void processorCommand(ProcessorState &s, DspCommand &cmd) {
        if (auto *p = std::get_if<PrepareDsp>(&cmd)) {
            auto &cfg = p->config;
            s.run = cfg.run;
            if (!preparing(cfg.run) || !p->queue) {
                releaseProcessor(s);
                return;
            }
            s.queue = p->queue;
            s.processor = std::make_unique<AudioProcessor>(cfg, callbacks.output);
            if (callbacks.prepare)
                callbacks.prepare(cfg);
            if (preparing(cfg.run))
                inbox.post(ProcessorReady{cfg.run});
            else
                releaseProcessor(s);
        } else if (auto *end = std::get_if<CaptureEnd>(&cmd)) {
            if (s.run == end->run)
                s.end = *end;
        } else if (s.run == std::get<CancelRun>(cmd).run)
            releaseProcessor(s);
    }
    bool processOne(ProcessorState &s) {
        if (!s.processor || !active(*s.run))
            return false;
        if (s.end && s.queue->consumed() == s.end->packetWatermark) {
            auto end = *s.end;
            s.end.reset();
            s.processor->finishInterval();
            if (callbacks.seal && active(end.run))
                callbacks.seal(end.run, CutReason::Drain);
            inbox.endOfInput(end.run, [&](auto cutoff) {
                if (callbacks.end)
                    callbacks.end({end.run, cutoff});
            });
            return false;
        }
        return s.queue->pop([&](const CapturedPacket &p) { s.processor->push(p); },
                            [&](RunKey r) {
                                s.processor->finishInterval();
                                if (callbacks.seal && active(r))
                                    callbacks.seal(r, CutReason::Idle);
                            });
    }
    void processorLoop(std::stop_token stop) {
        ProcessorState s;
        HANDLE events[]{dsp.available, data};
        while (!stop.stop_requested()) {
            try {
                for (auto &command : dsp.take())
                    processorCommand(s, command);
                if (processOne(s))
                    continue;
            } catch (const MediaFoundationUnavailable &) {
                if (s.run)
                    inbox.post(Failed{*s.run, WaitReason::MediaFoundation});
                releaseProcessor(s);
            } catch (const std::exception &) {
                if (s.run)
                    inbox.post(Failed{*s.run, WaitReason::Configuration});
                releaseProcessor(s);
            }
            WaitForMultipleObjects(2, events, FALSE, INFINITE);
        }
        releaseProcessor(s);
    }
    void captureCommand(CaptureState &s, CaptureCommand &command, HRESULT com) {
        if (auto *prep = std::get_if<PrepareEndpoint>(&command)) {
            auto r = prep->run;
            s.run = r;
            if (!preparing(r)) {
                inbox.post(Released{r, Owner::Endpoint});
                s.run.reset();
                return;
            }
            check(com, "capture MTA");
            if (!s.monitor)
                s.monitor = std::make_unique<Monitor>(changed);
            s.endpoint = std::make_unique<Endpoint>(*s.monitor, ++s.epoch, audio);
            s.endpoint->queue->observe(inbox.metrics());
            s.identity = s.endpoint->identity;
            if (preparing(r))
                inbox.post(EndpointReady{r, s.endpoint->format, QString::fromStdWString(s.endpoint->friendlyName).toStdString()});
        } else if (auto *p = std::get_if<PrepareProcessor>(&command)) {
            dsp.post(PrepareDsp{*p, s.run == p->run && s.endpoint ? s.endpoint->queue : nullptr});
        } else if (auto *start = std::get_if<StartCapture>(&command)) {
            if (s.run != start->run || !s.endpoint)
                return;
            if (inbox.initiateCaptureStart(start->run, [&] { s.endpoint->start(); })) {
                s.running = true;
                if (inbox.acceptingCapture(start->run))
                    inbox.post(Started{start->run});
                else
                    s.stop();
            }
        } else if (auto *cut = std::get_if<CutAndDrain>(&command)) {
            if (s.run != cut->run || !s.endpoint)
                return;
            s.stop();
            std::optional<CaptureEnd> marker;
            inbox.captureEnd(cut->run, [&](auto cutoff) {
                marker = CaptureEnd{cut->run, s.endpoint->queue->watermark(), cutoff};
            });
            if (marker)
                dsp.post(*marker);
        } else if (auto *cancel = std::get_if<CancelRun>(&command)) {
            dsp.post(*cancel);
            if (s.run == cancel->run) {
                s.stop();
                s.endpoint.reset();
                s.run.reset();
                inbox.post(Released{cancel->run, Owner::Endpoint});
            }
        }
    }
    void endpointChanged(CaptureState &s) {
        if (!s.monitor)
            return;
        auto now = s.monitor->current();
        if (now == s.identity)
            return;
        s.identity = std::move(now);
        if (s.run) {
            s.stop();
            inbox.post(Failed{*s.run, WaitReason::Endpoint});
        }
        if (s.identity)
            inbox.post(ConditionChanged{WaitReason::Endpoint});
    }
    void readOne(CaptureState &s) {
        if (!s.running)
            return;
        auto packet = s.endpoint->read(inbox, *s.run);
        using Status = PacketResult::Status;
        if (packet.status == Status::Empty)
            return;
        if (packet.status != Status::Data) {
            s.stop();
            inbox.publishCaptureGap(StreamGap{*s.run, packet.source,
                                              packet.status == Status::Full ? GapReason::CapacityExceeded
                                                                            : GapReason::InputDiscontinuity});
            return;
        }
        auto &span = *packet.source;
        const SourcePosition cutoff{span.epoch, span.sampleRate, span.endFrame, span.endTime};
        if (inbox.publishCapture(*s.run, cutoff, [&] {
                s.endpoint->queue->commit();
                data.signal();
            })) {
            s.lastCutoff = cutoff;
            s.idleAt = std::chrono::steady_clock::now() + 1s;
            audio.signal(); // Recheck one packet at a time, giving control events priority.
        }
    }
    void idle(CaptureState &s) {
        s.idleAt.reset();
        endpointChanged(s);
        if (!s.running || !inbox.acceptingCapture(*s.run))
            return;
        if (s.endpoint->readable()) {
            readOne(s);
            return;
        }
        if (!s.endpoint->queue->stageIdle(*s.run)) {
            s.stop();
            inbox.publishCaptureGap(StreamGap{*s.run, {}, GapReason::CapacityExceeded});
            return;
        }
        if (inbox.publishCapture(*s.run, s.lastCutoff, [&] {
                s.endpoint->queue->commit();
                data.signal();
            }))
            s.endpoint->clock->idle();
    }
    void captureLoop(std::stop_token stop) {
        const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            CaptureState s;
            HANDLE events[]{cap.available, changed, audio};
            while (!stop.stop_requested()) {
                try {
                    for (auto &command : cap.take()) {
                        try {
                            captureCommand(s, command, com);
                        } catch (const std::exception &) {
                            if (s.run) {
                                s.stop();
                                inbox.post(Failed{*s.run, WaitReason::Endpoint});
                            }
                        }
                    }
                    auto delay = INFINITE;
                    if (s.idleAt)
                        delay = static_cast<DWORD>(
                            std::max<int64_t>(0, std::chrono::ceil<std::chrono::milliseconds>(
                                                     *s.idleAt - std::chrono::steady_clock::now())
                                                     .count()));
                    auto event = WaitForMultipleObjects(3, events, FALSE, delay);
                    if (event == WAIT_OBJECT_0 + 1)
                        endpointChanged(s);
                    else if (event == WAIT_OBJECT_0 + 2)
                        readOne(s);
                    else if (event == WAIT_TIMEOUT)
                        idle(s);
                } catch (const std::exception &) {
                    if (s.run) {
                        s.stop();
                        inbox.post(Failed{*s.run, WaitReason::Endpoint});
                    }
                }
            }
            s.stop();
            s.endpoint.reset();
            if (s.run)
                inbox.post(Released{*s.run, Owner::Endpoint});
        }
        if (SUCCEEDED(com))
            CoUninitialize();
    }
};
WasapiCapture::WasapiCapture(ResultInbox &inbox, AudioCallbacks callbacks)
    : impl_(std::make_unique<Impl>(inbox, std::move(callbacks))) {}
WasapiCapture::~WasapiCapture() = default;
void WasapiCapture::dispatch(const Effect &effect) {
    std::visit(
        [this](const auto &e) {
            if constexpr (std::is_constructible_v<CaptureCommand, decltype(e)>)
                impl_->cap.post(e);
        },
        effect);
}
} // namespace myasr::audio
