#include "cloud/FileTranscriber.h"
#include "cloud/CloudFailure.h"
#include "json.hpp"
#include <QDateTime>
#include <QLocale>
#include <QUuid>
#include <algorithm>
#include <charconv>
#include <thread>
#include <windows.h>
#include <winhttp.h>

namespace myasr::cloud {
using namespace core;
using namespace std::chrono_literals;
namespace {
constexpr size_t maxSamples = 30 * 16000, maxWaitingBytes = 2 * 1024 * 1024, maxWaitingCount = 32;
constexpr size_t maxResponseBytes = 256 * 1024;
constexpr auto residence = 5s, requestLimit = 30s;
constexpr uint64_t wavLength(size_t samples) { return 44 + 2ULL * samples; }
struct Encoded {
    std::string boundary;
    std::deque<net::Buffer> parts;
    uint32_t length{};
};
void append(net::Bytes &out, std::string_view s) { out.insert(out.end(), s.begin(), s.end()); }
void le(net::Bytes &out, uint32_t value, unsigned count) {
    for (unsigned i = 0; i < count; ++i)
        out.push_back(static_cast<uint8_t>(value >> (i * 8)));
}
Encoded encode(const audio::Segment &segment, const CloudModelSpec &spec, const std::string &language) {
    auto wave = std::make_shared<net::Bytes>();
    const uint64_t dataSize = 2ULL * segment.samples->size();
    const auto length = wavLength(segment.samples->size());
    if (length > 25000000)
        throw std::length_error("wave size");
    wave->reserve(length);
    append(*wave, "RIFF");
    le(*wave, static_cast<uint32_t>(36 + dataSize), 4);
    append(*wave, "WAVEfmt ");
    le(*wave, 16, 4);
    le(*wave, 1, 2);
    le(*wave, 1, 2);
    le(*wave, 16000, 4);
    le(*wave, 32000, 4);
    le(*wave, 2, 2);
    le(*wave, 16, 2);
    append(*wave, "data");
    le(*wave, static_cast<uint32_t>(dataSize), 4);
    for (float v : *segment.samples)
        le(*wave, static_cast<uint16_t>(audio::quantize(v)), 2);
    Encoded out;
    std::string_view content(reinterpret_cast<const char *>(wave->data()), wave->size());
    do {
        out.boundary = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    } while (content.find(out.boundary) != content.npos);
    auto field = [&](std::string_view name, std::string_view value) {
        return "--" + out.boundary + "\r\nContent-Disposition: form-data; name=\"" + std::string(name) +
               "\"\r\n\r\n" + std::string(value) + "\r\n";
    };
    auto prefix = field("model", spec.id) + field("response_format", "json") +
                  field("languages[]", language) + "--" + out.boundary +
                  "\r\nContent-Disposition: form-data; name=\"file\"; "
                  "filename=\"segment.wav\"\r\nContent-Type: audio/wav\r\n\r\n";
    auto suffix = "\r\n--" + out.boundary + "--\r\n";
    out.length = static_cast<uint32_t>(prefix.size() + wave->size() + suffix.size());
    out.parts = {std::make_shared<net::Bytes>(prefix.begin(), prefix.end()), std::move(wave),
                 std::make_shared<net::Bytes>(suffix.begin(), suffix.end())};
    return out;
}
using Json = nlohmann::json;
Json parse(std::string_view body) {
    if (body.find('\0') != body.npos)
        return {};
    return Json::parse(body, nullptr, false);
}
bool quota(const Json &body) {
    if (!body.is_object() || !body.contains("error") || !body["error"].is_object())
        return false;
    const auto &error = body["error"];
    for (auto key : {"code", "type"})
        if (error.contains(key) &&
            (error[key] == "insufficient_quota" || error[key] == "billing_hard_limit_reached"))
            return true;
    return false;
}
} // namespace

bool transientHttpStatus(unsigned status) {
    return status == 408 || status == 429 || (status >= 500 && status <= 599);
}

std::optional<WaitReason> httpAccessFailure(unsigned status) {
    if (status == 401 || status == 403)
        return WaitReason::Credentials;
    if (status == 407)
        return WaitReason::Proxy;
    return {};
}

bool credentialErrorCode(std::string_view code) {
    return code == "invalid_api_key" || code == "api_key_expired" || code == "expired_api_key" ||
           code == "api_key_revoked" || code == "revoked_api_key" || code == "authentication_error" ||
           code == "invalid_token" || code == "token_expired" || code == "expired_token" ||
           code == "permission_denied" || code == "permission_error" || code == "access_denied" ||
           code == "insufficient_permissions";
}

WaitReason classifyHttpFailure(unsigned status, std::string_view body) {
    if (auto reason = httpAccessFailure(status))
        return *reason;
    if (status == 429 && body.size() <= maxResponseBytes && quota(parse(body)))
        return WaitReason::AccountQuota;
    if (transientHttpStatus(status))
        return WaitReason::Network;
    if (body.size() <= maxResponseBytes) {
        const auto parsed = parse(body);
        const auto error = parsed.find("error");
        if (error != parsed.end()) {
            for (auto key : {"code", "type"}) {
                const auto value = error->find(key);
                if (value != error->end()) {
                    if (const auto* code = value->get_ptr<const std::string*>(); code && credentialErrorCode(*code))
                        return WaitReason::Credentials;
                }
            }
        }
    }
    return WaitReason::Configuration;
}
std::optional<TimePoint> retryAfter(std::string_view header, TimePoint now,
                                    std::chrono::system_clock::time_point wall) {
    if (header.empty() || header.size() > 128)
        return {};
    auto limit =
        std::chrono::duration_cast<std::chrono::seconds>(TimePoint::max() - std::max(TimePoint{}, now))
            .count();
    int64_t seconds{};
    if (header.find_first_not_of("0123456789") == header.npos) {
        auto parsed = std::from_chars(header.data(), header.data() + header.size(), seconds);
        if (parsed.ec == std::errc::result_out_of_range || seconds > limit)
            return TimePoint::max();
    } else {
        // HTTP uses an English, GMT-based timestamp independent of the machine's locale.
        const auto date = QLocale::c().toDateTime(QString::fromLatin1(header), "ddd, dd MMM yyyy HH:mm:ss t");
        if (!header.ends_with(" GMT") || !date.isValid())
            return {};
        auto remaining = date.toMSecsSinceEpoch() -
                         std::chrono::floor<std::chrono::milliseconds>(wall.time_since_epoch()).count();
        seconds = std::chrono::ceil<std::chrono::seconds>(std::chrono::milliseconds(remaining)).count();
    }
    if (seconds <= 0)
        return {};
    if (seconds > limit)
        return TimePoint::max();
    return now + std::chrono::seconds(seconds);
}
std::optional<TimePoint> observeHttpHeaders(ResultInbox &inbox, RunKey run, unsigned status,
                                            std::string_view header, TimePoint received,
                                            std::chrono::system_clock::time_point wall) {
    if (auto reason = httpAccessFailure(status))
        inbox.observeCloudRepair(run, *reason);
    if (!transientHttpStatus(status))
        return {};
    auto deadline = retryAfter(header, received, wall);
    if (deadline)
        inbox.observeRetryAfter(run, *deadline);
    return deadline;
}
namespace {
struct Receipt {
    net::Transfer transfer;
    net::Event event;
    std::optional<TimePoint> retryAfter;
    std::optional<std::string> body;
    std::optional<WaitReason> failure;
    bool oversized{};
};
struct Pending {
    audio::Segment segment;
    TimePoint expires, enqueued;
};
struct Mail {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Pending> waiting;
    std::deque<Gap> discarded;
    std::deque<Receipt> events;
    size_t samples{};
    uint64_t lastSeq{};
    bool cancel{}, end{};
    std::optional<TimePoint> drainDeadline;
    void drop() {
        auto &s = waiting.front().segment;
        samples -= s.samples->size();
        discarded.emplace_back(Gap{s.turn, s.source, GapReason::QueueDropped});
        waiting.pop_front();
    }
};
// A request owns its sink and its bounded response. The owner arms one command
// at a time. An old sink cannot satisfy a command on the next request.
struct FileReceiver {
    std::mutex mutex;
    net::Transfer id{};
    std::optional<net::Stage> expected = net::Stage::Sent;
    bool closed{};
    unsigned status{};
    size_t writeSize{};
    std::string body;
    void expect(net::Stage stage, size_t count = 0) {
        std::lock_guard lock(mutex);
        expected = stage;
        writeSize = count;
    }
    void close() {
        std::lock_guard lock(mutex);
        closed = true;
    }
    bool accept(Receipt &receipt) {
        std::lock_guard lock(mutex);
        auto &e = receipt.event;
        if (!id || id != receipt.transfer)
            return false;
        if (e.stage == net::Stage::Released) {
            id = 0;
            closed = true;
            return true;
        }
        if (closed)
            return false;
        if (e.stage == net::Stage::Failed) {
            closed = true;
            receipt.failure = e.error == ERROR_WINHTTP_SECURE_FAILURE
                ? WaitReason::Certificate : WaitReason::Network;
            return true;
        }
        if (e.stage != expected || (e.stage == net::Stage::Written && e.count != writeSize) ||
            (e.stage == net::Stage::Data && e.frame != net::Frame::Http))
            return false;
        expected.reset();
        if (e.stage == net::Stage::Headers) {
            status = e.status;
            closed = httpAccessFailure(status).has_value() || status == 413;
        } else if (e.stage == net::Stage::Data) {
            receipt.oversized = e.data.size() > maxResponseBytes - body.size();
            if (e.data.empty() || receipt.oversized) {
                closed = true;
                receipt.body.emplace(std::move(body));
                if (status < 200 || status >= 300) {
                    const std::string_view error = receipt.oversized ? std::string_view{} : *receipt.body;
                    receipt.failure = classifyHttpFailure(status, error);
                }
            } else {
                body.append(reinterpret_cast<const char *>(e.data.data()), e.data.size());
            }
            net::Bytes{}.swap(e.data);
        }
        return true;
    }
};
} // namespace
struct FileTranscriber::Impl {
    ResultInbox &inbox;
    net::Transport &wire;
    const PrepareRoute config;
    Clock clock;
    WallClock wall;
    std::shared_ptr<Mail> mail = std::make_shared<Mail>();
    const CloudModelSpec *spec;
    net::Transfer id{};
    std::shared_ptr<FileReceiver> receiver;
    enum class Phase { Send, Write, Headers, Read, Closing } phase = Phase::Closing;
    TurnKey turn{};
    SourceSpan source{};
    TimePoint expires{};
    std::deque<net::Buffer> parts;
    size_t pendingBytes{};
    uint64_t wavBytes{};
    bool attemptedWrite{}, drained{}, retiring{}, rejectedSize{};
    unsigned status{};
    std::optional<TimePoint> retry;
    std::thread worker;
    Impl(ResultInbox &i, net::Transport &t, PrepareRoute p, Clock c, WallClock w)
        : inbox(i), wire(t), config(std::move(p)), clock(std::move(c)), wall(std::move(w)),
          spec(findModel(config.route, config.model)), worker([this] { loop(); }) {}
    void close() {
        if (phase == Phase::Closing)
            return;
        phase = Phase::Closing;
        receiver->close();
        parts.clear();
        if (id)
            wire.cancel(id);
    }
    void fault(WaitReason why, GapReason gap, std::optional<FileSizeIssue> size = {}) {
        if (requiresCloudRepair(why))
            inbox.observeCloudRepair(config.run, why);
        inbox.publish(Gap{turn, source, gap, size});
        inbox.post(Failed{config.run, why, retry});
        retiring = true;
        close();
    }
    void start(audio::Segment segment) {
        turn = segment.turn;
        inbox.metrics().record({Milestone::Request,turn,segment.source});
        source = segment.source;
        wavBytes = wavLength(segment.samples->size());
        auto payload = encode(segment, *spec, config.language);
        segment.samples.reset();
        parts = std::move(payload.parts);
        attemptedWrite = false;
        retry.reset();
        status = 0;
        phase = Phase::Send;
        std::weak_ptr<Mail> weak = mail;
        receiver = std::make_shared<FileReceiver>();
        expires = clock() + requestLimit;
        bool allowed = inbox.initiateAudio(config.run, [&] {
            std::lock_guard starting(receiver->mutex);
            id = wire.start(net::FileRequest{config.cloudKey, std::move(payload.boundary), payload.length,
                                             net::admission(inbox, config.run)},
                            [weak, receiver = receiver, &inbox = inbox, run = config.run,
                             steady = clock, wall = wall](net::Transfer transfer, net::Event event) {
                                if (auto m = weak.lock()) {
                                    Receipt receipt{transfer, std::move(event)};
                                    if (!receiver->accept(receipt))
                                        return;
                                    // Audio producers can enter Mail under the inbox lock. Observe first.
                                    const auto &e = receipt.event;
                                    if (e.stage == net::Stage::Headers)
                                        receipt.retryAfter = observeHttpHeaders(inbox, run, e.status, e.retryAfter,
                                                                                steady(), wall());
                                    if (receipt.failure && requiresCloudRepair(*receipt.failure))
                                        inbox.observeCloudRepair(run, *receipt.failure);
                                    std::lock_guard lock(m->mutex);
                                    m->events.push_back(std::move(receipt));
                                    m->changed.notify_one();
                                }
                            });
            receiver->id = id;
        });
        if (!allowed) {
            retiring = true;
            close();
        } else if (!id)
            fault(WaitReason::Network, GapReason::RecognitionFailed);
    }
    void writeNext() {
        if (parts.empty()) {
            phase = Phase::Headers;
            receiver->expect(net::Stage::Headers);
            wire.headers(id);
            return;
        }
        auto part = std::move(parts.front());
        parts.pop_front();
        pendingBytes = part->size();
        attemptedWrite = true;
        phase = Phase::Write;
        receiver->expect(net::Stage::Written, pendingBytes);
        wire.write(id, std::move(part));
    }
    void readNext() {
        receiver->expect(net::Stage::Data);
        wire.read(id);
    }
    void complete(const Receipt &receipt) {
        inbox.metrics().record({Milestone::Response,turn,source,
            std::chrono::duration_cast<std::chrono::microseconds>(clock()-(expires-requestLimit)).count()});
        if (status >= 200 && status < 300) {
            const auto json = receipt.oversized ? Json{} : parse(*receipt.body);
            if (json.is_object() && json.contains("text") && json["text"].is_string()) {
                auto &text = json["text"].get_ref<const std::string &>();
                if (text.size() <= maxCaptionTextBytes)
                    inbox.publish(Final{turn, source, text});
                else
                    inbox.publish(Gap{turn, source, GapReason::TextLimit});
            } else
                inbox.publish(Gap{turn, source, receipt.oversized ? GapReason::TextLimit : GapReason::InvalidText});
            rejectedSize = false;
            close();
            return;
        }
        fault(*receipt.failure, status >= 500 && attemptedWrite
            ? GapReason::ResultUnknown : GapReason::RecognitionFailed);
    }
    void event(Receipt receipt) {
        const auto &e = receipt.event;
        if (!id || id != receipt.transfer)
            return;
        if (e.stage == net::Stage::Released) {
            id = 0;
            if (phase != Phase::Closing)
                fault(WaitReason::Network,
                      attemptedWrite ? GapReason::ResultUnknown : GapReason::RecognitionFailed);
            return;
        }
        if (phase == Phase::Closing)
            return;
        if (e.stage == net::Stage::Failed) {
            fault(*receipt.failure, attemptedWrite ? GapReason::ResultUnknown : GapReason::RecognitionFailed);
        } else if (phase == Phase::Send && e.stage == net::Stage::Sent)
            writeNext();
        else if (phase == Phase::Write && e.stage == net::Stage::Written && e.count == pendingBytes)
            writeNext();
        else if (phase == Phase::Headers && e.stage == net::Stage::Headers) {
            status = e.status;
            if (auto reason = httpAccessFailure(status)) {
                fault(*reason, GapReason::RecognitionFailed);
                return;
            }
            if (status == 413) {
                const FileSizeIssue size{wavBytes, true};
                if (rejectedSize) {
                    fault(WaitReason::Configuration, GapReason::FileSize, size);
                } else {
                    rejectedSize = true;
                    inbox.publish(Gap{turn, source, GapReason::FileSize, size});
                    close();
                }
                return;
            }
            retry = receipt.retryAfter;
            phase = Phase::Read;
            readNext();
        } else if (phase == Phase::Read && e.stage == net::Stage::Data) {
            if (receipt.body)
                complete(receipt);
            else
                readNext();
        }
    }
    void measureQueue() {
        auto& m=*mail;
        inbox.metrics().queue(QueueKind::File,m.waiting.size(),m.samples*sizeof(float),
            m.waiting.empty() ? std::nullopt : std::optional(m.waiting.front().enqueued));
    }
    void loop() {
        if (!spec || spec->field != LanguageField::MultipartLanguages || !spec->supports(config.language)) {
            inbox.post(Failed{config.run, WaitReason::Configuration});
            retiring = true;
        } else if (!net::validToken(config.cloudKey)) {
            inbox.post(Failed{config.run, WaitReason::Credentials});
            retiring = true;
        } else
            inbox.post(RouteReady{config.run});
        auto &m = *mail;
        std::unique_lock lock(m.mutex);
        for (;;) {
            auto now = clock();
            if (!retiring && (m.cancel || (m.drainDeadline && now >= *m.drainDeadline))) {
                retiring = true;
                lock.unlock();
                inbox.checkDeadline(config.run);
                close();
                lock.lock();
                continue;
            }
            if (retiring) {
                m.waiting.clear();
                m.samples = 0;
                measureQueue();
                m.discarded.clear();
                if (!id)
                    break;
            } else if (id && phase != Phase::Closing && now >= expires) {
                lock.unlock();
                fault(WaitReason::Network, attemptedWrite ? GapReason::ResultUnknown : GapReason::Timeout);
                lock.lock();
                continue;
            }
            while (!m.waiting.empty() && m.waiting.front().expires <= now)
                m.drop();
            measureQueue();
            if (!m.discarded.empty()) {
                auto gap = std::move(m.discarded.front());
                m.discarded.pop_front();
                lock.unlock();
                inbox.publish(std::move(gap));
                lock.lock();
                continue;
            }
            if (!m.events.empty()) {
                auto item = std::move(m.events.front());
                m.events.pop_front();
                lock.unlock();
                event(std::move(item));
                lock.lock();
                continue;
            }
            if (!retiring && !id && !m.waiting.empty()) {
                auto s = std::move(m.waiting.front().segment);
                m.samples -= s.samples->size();
                m.waiting.pop_front();
                measureQueue();
                lock.unlock();
                start(std::move(s));
                lock.lock();
                continue;
            }
            if (!retiring && !drained && m.end && m.waiting.empty() && phase == Phase::Closing) {
                drained = true;
                lock.unlock();
                inbox.drained(config.run);
                lock.lock();
                continue;
            }
            std::optional<TimePoint> next;
            if (!retiring) {
                next = m.drainDeadline;
                if (id && phase != Phase::Closing)
                    next = std::min(next.value_or(expires), expires);
                if (!m.waiting.empty())
                    next = std::min(next.value_or(m.waiting.front().expires), m.waiting.front().expires);
            }
            if (next)
                m.changed.wait_for(lock, *next - clock());
            else
                m.changed.wait(lock);
        }
        m.cancel = true;
        lock.unlock();
        inbox.post(Released{config.run, Owner::Route});
    }
};
FileTranscriber::FileTranscriber(ResultInbox &inbox, net::Transport &wire, PrepareRoute p, Clock clock,
                                 WallClock wall)
    : d(std::make_unique<Impl>(inbox, wire, std::move(p), std::move(clock), std::move(wall))) {}
FileTranscriber::~FileTranscriber() {
    cancel(d->config.run);
    d->worker.join();
}
void FileTranscriber::enqueue(audio::Segment s) {
    auto &m = *d->mail;
    std::lock_guard lock(m.mutex);
    if (m.cancel || m.end || s.turn.run != d->config.run || s.turn.seq <= m.lastSeq)
        return;
    m.lastSeq = s.turn.seq;
    auto n = s.samples ? s.samples->size() : 0;
    if (n > maxSamples)
        m.discarded.emplace_back(
            Gap{s.turn, s.source, GapReason::FileSize, FileSizeIssue{wavLength(n), false}});
    else if (!n || s.end16 < s.begin16 || s.end16 - s.begin16 != n)
        m.discarded.emplace_back(Gap{s.turn, s.source, GapReason::RecognitionFailed});
    else {
        auto now = d->clock();
        while (!m.waiting.empty() &&
               (m.waiting.front().expires <= now || m.waiting.size() >= maxWaitingCount ||
                m.samples + n > maxSamples || (m.samples + n) * sizeof(float) > maxWaitingBytes))
            m.drop();
        m.samples += n;
        m.waiting.push_back({std::move(s), now + residence,std::chrono::steady_clock::now()});
    }
    d->measureQueue();
    m.changed.notify_one();
}
void FileTranscriber::end(audio::EndOfInput e) {
    auto &m = *d->mail;
    std::lock_guard lock(m.mutex);
    if (e.run == d->config.run) {
        m.end = true;
        m.changed.notify_one();
    }
}
void FileTranscriber::cutAndDrain(CutAndDrain cut) {
    auto &m = *d->mail;
    std::lock_guard lock(m.mutex);
    if (cut.run == d->config.run && !m.drainDeadline) {
        m.drainDeadline = cut.deadline;
        m.changed.notify_one();
    }
}
void FileTranscriber::cancel(RunKey run) {
    auto &m = *d->mail;
    std::lock_guard lock(m.mutex);
    if (run == d->config.run) {
        m.cancel = true;
        m.changed.notify_one();
    }
}
void FileTranscriber::clockChanged() {
    std::lock_guard lock(d->mail->mutex);
    d->mail->changed.notify_one();
}
} // namespace myasr::cloud
