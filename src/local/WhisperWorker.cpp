#include "local/WhisperWorker.h"
#include "local/CpuBackend.h"
#include "audio/Segmenter.h"
#include "local/WhisperOptions.h"
#include <algorithm>
#include <cstring>
#include <thread>

namespace myasr::local {
using namespace std::chrono_literals;
namespace {
using Steady = std::chrono::steady_clock;
constexpr size_t sampleRate = WHISPER_SAMPLE_RATE;
constexpr size_t sampleLimit = 30 * sampleRate;
static_assert(sampleLimit * sizeof(float) == 1920000);
constexpr size_t countLimit = 16;
constexpr auto residence = 5s;
struct Reader {
    ModelLease &file;
    bool eof{}, error{};
    static size_t read(void *ptr, void *dst, size_t size) {
        auto &self = *static_cast<Reader *>(ptr);
        size_t done = 0;
        while (done < size && !self.eof) {
            const auto n = self.file.read(static_cast<char *>(dst) + done, size - done);
            if (n <= 0) {
                self.eof = true;
                self.error = n < 0;
                std::memset(static_cast<char *>(dst) + done, 0, size - done);
                break;
            }
            done += size_t(n);
        }
        return done;
    }
};
} // namespace
Decode whisperEngine(ModelLease &lease, const std::string &language) {
    audio::installWhisperLogHook();
    if (!ensureCpuBackend() || whisper_lang_id(language.c_str()) < 0 || !lease.rewind())
        return {};
    Reader reader{lease};
    whisper_model_loader loader{&reader, Reader::read, [](void *p) { return static_cast<Reader *>(p)->eof; },
                                [](void *) {}};
    auto config = whisper_context_default_params();
    config.use_gpu = false;
    std::shared_ptr<whisper_context> ctx(whisper_init_with_params(&loader, config), whisper_free);
    if (!ctx || reader.error || (language != "en" && !whisper_is_multilingual(ctx.get())))
        return {};
    return [ctx, language](const Segment &segment, const std::atomic_bool &abort) -> Decoded {
        auto params = detail::decodeParams(language.c_str(), abort);
        std::span<const float> pcm = *segment.samples;
        std::vector<float> padded;
        if (pcm.size() < sampleRate / 10) {
            padded.assign(pcm.begin(), pcm.end());
            padded.resize(sampleRate / 5, 0);
            pcm = padded;
        }
        if (whisper_full(ctx.get(), params, pcm.data(), int(pcm.size())) != 0)
            return GapReason::RecognitionFailed;
        std::string result;
        const auto count = whisper_full_n_segments(ctx.get());
        for (int i = 0; i < count; ++i) {
            const auto *text = whisper_full_get_segment_text(ctx.get(), i);
            if (!text)
                return GapReason::RecognitionFailed;
            auto available = maxCaptionTextBytes - result.size();
            auto n = strnlen(text, available + 1);
            if (n > available)
                return GapReason::TextLimit;
            result.append(text, n);
        }
        return result;
    };
}

struct WhisperWorker::Impl {
    struct Pending {
        Segment segment;
        TimePoint expires;
    };
    ResultInbox &inbox;
    EngineFactory factory;
    std::mutex mutex;
    std::condition_variable cv;
    std::optional<RunKey> run;
    std::shared_ptr<ModelLease> lease;
    std::string language;
    std::atomic_bool abort{};
    bool cancelled{}, ended{}, busy{}, stopping{};
    std::deque<Pending> queue;
    size_t samples{};
    // enqueue/end can hold the inbox admission lock. Neither producer nor worker
    // may publish into the inbox while holding this worker's mutex.
    std::deque<Gap> notices;
    std::thread inference, monitor;

    Impl(ResultInbox &in, EngineFactory f) : inbox(in), factory(std::move(f)), inference([this] { work(); }) {
        try {
            monitor = std::thread([this] { watch(); });
        } catch (...) {
            stop();
            inference.join();
            throw;
        }
    }
    void stop() {
        std::lock_guard lock(mutex);
        stopping = cancelled = abort = true;
        cv.notify_all();
    }
    ~Impl() {
        stop();
        inference.join();
        monitor.join();
    }
    void measureQueue() {
        inbox.metrics().queue(QueueKind::Local,queue.size(),samples*sizeof(float),
            queue.empty() ? std::nullopt : std::optional(queue.front().expires-residence));
    }
    void clearQueue() {
        queue.clear();
        samples = 0;
        measureQueue();
    }
    void dropFront() {
        auto &s = queue.front().segment;
        notices.emplace_back(Gap{s.turn, s.source, GapReason::QueueDropped});
        samples -= s.samples->size();
        queue.pop_front();
        measureQueue();
    }
    void expire(TimePoint now) {
        while (!queue.empty() && queue.front().expires <= now)
            dropFront();
    }
    void admit(Segment s) {
        std::lock_guard lock(mutex);
        if (s.turn.run != run || abort || ended)
            return;
        auto now = Steady::now();
        expire(now);
        auto n = s.samples ? s.samples->size() : 0;
        if (!n || n > sampleLimit || s.end16 - s.begin16 != n) {
            notices.emplace_back(Gap{s.turn, s.source, GapReason::RecognitionFailed});
        } else {
            while (queue.size() >= countLimit || samples + n > sampleLimit)
                dropFront();
            samples += n;
            queue.push_back({std::move(s), now + residence});
            measureQueue();
        }
        cv.notify_all();
    }
    void watch() {
        std::unique_lock lock(mutex);
        while (!stopping) {
            const auto now = Steady::now();
            expire(now);
            if (!notices.empty()) {
                auto note = std::move(notices.front());
                notices.pop_front();
                lock.unlock();
                inbox.publish(std::move(note));
                lock.lock();
            } else if (ended && queue.empty() && !busy && !abort) {
                const auto key = *run;
                ended = false;
                lock.unlock();
                inbox.drained(key);
                lock.lock();
            } else {
                auto due = queue.empty() ? TimePoint::max() : queue.front().expires;
                if (due == TimePoint::max())
                    cv.wait(lock);
                else
                    cv.wait_until(lock, due);
            }
        }
    }
    void work() {
        std::unique_lock lock(mutex);
        while (!stopping) {
            cv.wait(lock, [&] { return stopping || run.has_value(); });
            if (stopping)
                break;
            const auto key = *run;
            auto held = std::move(lease);
            auto lang = language;
            lock.unlock();
            Decode decode;
            try {
                if (!abort && inbox.initiatePreparation(key, [] {}))
                    decode = factory(*held, lang);
            } catch (const std::exception &) {
            }
            if (!abort) {
                if (decode)
                    inbox.post(RouteReady{key});
                else
                    inbox.post(Failed{key, WaitReason::Model});
            }
            lock.lock();
            while (!stopping && !cancelled) {
                expire(Steady::now());
                if (!decode || abort || queue.empty()) {
                    cv.wait(lock);
                    continue;
                }
                auto s = std::move(queue.front().segment);
                queue.pop_front();
                auto n = s.samples->size();
                samples -= n;
                measureQueue();
                const auto duration = std::chrono::nanoseconds(1000000000ULL * n / sampleRate);
                busy = true;
                cv.notify_all();
                lock.unlock();
                Decoded result = GapReason::RecognitionFailed;
                auto admitted = inbox.beginInference(s.turn, s.source, duration);
                if (admitted && !abort) {
                    const auto started=Steady::now();
                    try { result = decode(s, abort); }
                    catch (const std::exception &) { result = GapReason::RecognitionFailed; }
                    inbox.metrics().record({Milestone::InferenceDone,s.turn,s.source,
                        std::chrono::duration_cast<std::chrono::microseconds>(Steady::now()-started).count()});
                }
                s.samples.reset();
                lock.lock();
                if (admitted && !abort) {
                    const auto *error = std::get_if<GapReason>(&result);
                    lock.unlock();
                    if (error)
                        inbox.publish(Gap{s.turn, s.source, *error});
                    else
                        inbox.publish(Final{s.turn, s.source, std::get<std::string>(std::move(result))});
                    lock.lock();
                }
                busy = false;
                cv.notify_all();
            }
            run.reset();
            clearQueue();
            lock.unlock();
            // Destroy the context on its owner thread before unlocking the model file.
            decode = {};
            held.reset();
            inbox.post(Released{key, Owner::Route});
            lock.lock();
        }
    }
};
WhisperWorker::WhisperWorker(ResultInbox &in, EngineFactory f)
    : d(std::make_unique<Impl>(in, std::move(f))) {}
WhisperWorker::~WhisperWorker() = default;
void WhisperWorker::prepare(std::shared_ptr<ModelLease> model, std::string lang) {
    std::lock_guard lock(d->mutex);
    d->run = model->run;
    d->lease = std::move(model);
    d->language = std::move(lang);
    d->ended = d->cancelled = d->abort = false;
    d->cv.notify_all();
}
void WhisperWorker::enqueue(Segment s) { d->admit(std::move(s)); }
void WhisperWorker::end(audio::EndOfInput e) {
    std::lock_guard lock(d->mutex);
    if (d->run == e.run && !d->abort) {
        d->ended = true;
        d->cv.notify_all();
    }
}
void WhisperWorker::cancel(RunKey key) {
    std::lock_guard lock(d->mutex);
    if (d->run != key)
        return;
    d->cancelled = d->abort = true;
    d->ended = false;
    d->notices.clear();
    d->clearQueue();
    d->cv.notify_all();
}
} // namespace myasr::local
