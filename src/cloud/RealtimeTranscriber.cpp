#include "cloud/RealtimeTranscriber.h"
#include "cloud/CloudFailure.h"
#include "cloud/RealtimeTurnMap.h"
#include "json.hpp"
#include <QByteArray>
#include <algorithm>
#include <atomic>
#include <thread>
#include <windows.h>
#include <winhttp.h>

namespace myasr::cloud {
using namespace core;
using namespace std::chrono_literals;
namespace {
using Json = nlohmann::json;
using Wall = std::function<std::chrono::system_clock::time_point()>;
constexpr size_t messageLimit = 256 * 1024;
const Json &field(const Json &object, const char *key) {
    static const Json missing;
    auto it = object.find(key);
    return it == object.end() ? missing : *it;
}
Json update(const CloudModelSpec &spec, const std::string &language) {
    Json transcription{{"model", spec.id}};
    if (spec.field == LanguageField::RealtimeLanguages)
        transcription["languages"] = Json::array({language});
    else
        transcription["language"] = language;
    Json input{{"format", {{"type", "audio/pcm"}, {"rate", 24000}}},
               {"transcription", transcription},
               {"turn_detection", nullptr}};
    return {{"type", "session.update"},
            {"event_id", "configure"},
            {"session", {{"type", "transcription"}, {"audio", {{"input", input}}}}}};
}
bool accepted(const Json &session, const std::string &model, const std::string &language) {
    const auto &input = field(field(session, "audio"), "input");
    const auto &format = field(input, "format");
    const auto &transcription = field(input, "transcription");
    // A transcription-only session may omit turn_detection when server VAD is disabled.
    // Model, format, rate and language have no unambiguous configured default.
    if (field(session, "type") != "transcription" || field(format, "type") != "audio/pcm" ||
        field(format, "rate") != 24000 || !field(input, "turn_detection").is_null())
        return false;
    if (!transcription.is_object() || field(transcription, "model") != model)
        return false;
    const bool single = transcription.contains("language");
    const bool list = transcription.contains("languages");
    return (single || list) && (!single || transcription.at("language") == language) &&
           (!list || transcription.at("languages") == Json::array({language}));
}
std::optional<WaitReason> permanentError(const Json &error) {
    for (auto key : {"code", "type"}) {
        const auto &v = field(error, key);
        if (v == "insufficient_quota" || v == "billing_hard_limit_reached")
            return WaitReason::AccountQuota;
        if (const auto* code = v.get_ptr<const std::string*>(); code && credentialErrorCode(*code))
            return WaitReason::Credentials;
        if (v == "model_not_found" || v == "unsupported_model")
            return WaitReason::Configuration;
    }
    return {};
}
enum class Read { None, Http, Created, Updated, Active };
struct Receipt {
    net::Transfer transfer;
    net::Event event;
    TimePoint received;
    Json json;
    std::set<uint64_t> candidates;
    bool commitSent{};
    std::optional<WaitReason> failure;
    std::optional<TimePoint> retry;
};
constexpr size_t packetSize = 4800, pcmLimit = 96000, fifoLimit = 256;
// Preserve one FIFO record per upstream block. Packet-sized backing allocations can be
// released as their writes finish, even when one producer block fills the entire budget.
struct PcmBlock {
    SourceSpan source;
    uint64_t begin24;
    audio::SampleOrigin origin;
    size_t size;
    std::deque<audio::Buffer<std::byte>> pieces;
    PcmBlock(audio::Audio24 b, size_t &fill)
        : source(b.source), begin24(b.begin24), origin(b.origin), size(b.pcm16le->size()) {
        for (size_t offset = 0; offset < size;) {
            const auto length = std::min(packetSize - fill, size - offset);
            if (length == size)
                pieces.push_back(std::move(b.pcm16le));
            else {
                auto first = b.pcm16le->begin() + offset;
                pieces.push_back(std::make_shared<const std::vector<std::byte>>(first, first + length));
            }
            fill = (fill + length) % packetSize;
            offset += length;
        }
    }
};
using Input = std::variant<PcmBlock, audio::Cut, audio::EndOfInput>;
using Turn = RealtimeTurn;
struct Mail {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Receipt> receipts;
    std::deque<Input> fifo;
    size_t pcmBytes{}, records{}, packetFill{};
    std::deque<TimePoint> recordTimes;
    // A coalesced packet can outlive its FIFO record until Written. Preserve byte residence too.
    std::deque<std::pair<size_t,TimePoint>> byteTimes;
    void measure(Metrics& metrics) const {
        std::optional<TimePoint> oldest;
        if (!recordTimes.empty()) oldest=recordTimes.front();
        if (!byteTimes.empty()) oldest=std::min(oldest.value_or(TimePoint::max()),byteTimes.front().second);
        metrics.queue(QueueKind::Realtime,records,pcmBytes,oldest);
    }
    void accepted(Metrics& metrics,size_t bytes=0) {
        auto now=std::chrono::steady_clock::now();
        recordTimes.push_back(now);
        if(bytes) byteTimes.emplace_back(bytes,now);
        measure(metrics);
    }
    void consumedRecord(Metrics& metrics) {
        --records;
        recordTimes.pop_front();
        measure(metrics);
    }
    void writtenBytes(Metrics& metrics,size_t bytes) {
        pcmBytes-=bytes;
        while(bytes) {
            auto n=std::min(bytes,byteTimes.front().first);
            byteTimes.front().first-=n;
            bytes-=n;
            if(!byteTimes.front().first) byteTimes.pop_front();
        }
        measure(metrics);
    }
    void clearMetrics(Metrics& metrics) {
        records=pcmBytes=0;
        recordTimes.clear(); byteTimes.clear();
        measure(metrics);
    }
    bool ended{}, overflow{}, cancel{}, gateClosed{}, rotating{};
    size_t ingress{}, expectedWriteSize{};
    net::Transfer transfer{};
    std::optional<SourceSpan> rejected;
    enum class Write { None, Update, Append, Commit } write = Write::None;
    std::optional<TimePoint> deadline, writeDeadline, ackDeadline;
    uint64_t appendSeq{},cutSeq{};
    std::optional<SourceSpan> cutSource;
    std::optional<Turn> commitTurn;
    void recordCut(RunKey run, Metrics& metrics,TimePoint at) {
        if(!cutSource) return;
        Measurement event{Milestone::Cut,{run,++cutSeq},std::exchange(cutSource,{})};
        event.observed=at;
        metrics.record(event);
    }
    bool updateStarted{};
};
// The transport serializes callbacks. Tickets are armed for exactly one native response/read.
// Assemble at ingress so a conclusive recovery condition survives a subsequent UI revoke.
struct Receiver {
    ResultInbox &inbox;
    RunKey run;
    Clock clock;
    Wall wall;
    std::shared_ptr<Mail> mail;
    std::shared_ptr<RealtimeTurnMap> turns;
    Json config;
    std::string model, language;
    std::atomic<net::Transfer> headers{}, reading{};
    Read mode{};
    unsigned httpStatus{};
    std::string fragments;
    void expect(net::Transfer id, Read next) {
        mode = next;
        reading.store(id);
    }
    void receive(net::Transfer id, net::Event e) {
        // Publish ingress before sampling the clock or parsing a frame. The owner can
        // still process cancel/drain but cannot advance protocol timers past this receipt.
        {
            std::lock_guard lock(mail->mutex);
            if (!id || id != mail->transfer ||
                ((mail->cancel || mail->gateClosed) && e.stage != net::Stage::Released))
                return;
            auto expected = id;
            if ((e.stage == net::Stage::Headers || e.stage == net::Stage::Upgraded) &&
                !headers.compare_exchange_strong(expected, 0))
                return;
            if (e.stage == net::Stage::Data && !reading.compare_exchange_strong(expected, 0))
                return;
            ++mail->ingress;
        }
        struct Ingress {
            Mail &mail;
            ~Ingress() {
                std::lock_guard lock(mail.mutex);
                --mail.ingress;
                mail.changed.notify_one();
            }
        } ingress{*mail};
        Receipt receipt{id, std::move(e), clock()};
        auto &event = receipt.event;
        if (event.stage == net::Stage::Written) {
            // The owner still owns the write and PCM credit until it consumes Written.
            // A timely matching receipt disarms just its timer at ingress.
            std::lock_guard lock(mail->mutex);
            if (mail->writeDeadline && receipt.received < *mail->writeDeadline &&
                event.count == mail->expectedWriteSize)
                mail->writeDeadline.reset();
        }
        if (event.stage == net::Stage::Failed && event.error == ERROR_WINHTTP_SECURE_FAILURE)
            receipt.failure = WaitReason::Certificate;
        if (event.stage == net::Stage::Headers || event.stage == net::Stage::Upgraded) {
            httpStatus = event.status;
            receipt.retry =
                observeHttpHeaders(inbox, run, event.status, event.retryAfter, receipt.received, wall());
        }
        if (event.stage == net::Stage::Data) {
            const bool http = mode == Read::Http;
            const bool frameOk =
                http ? event.frame == net::Frame::Http
                     : (event.frame == net::Frame::Text || event.frame == net::Frame::TextFragment);
            if (!frameOk || event.data.size() > messageLimit - fragments.size())
                receipt.failure = http ? classifyHttpFailure(httpStatus, {}) : WaitReason::Network;
            else {
                if (!event.data.empty())
                    fragments.append(reinterpret_cast<const char *>(event.data.data()), event.data.size());
                if (http && event.data.empty())
                    receipt.failure = classifyHttpFailure(httpStatus, fragments);
                else if (!http && event.frame == net::Frame::Text) {
                    receipt.json = fragments.find('\0') == std::string::npos
                                       ? Json::parse(fragments, nullptr, false)
                                       : Json{};
                    fragments.clear();
                    const auto &type = field(receipt.json, "type");
                    bool updateStarted, operationsLive;
                    {
                        std::lock_guard lock(mail->mutex);
                        updateStarted = mail->updateStarted;
                        operationsLive = (!mail->ackDeadline || receipt.received < *mail->ackDeadline) &&
                                         (!mail->writeDeadline || receipt.received < *mail->writeDeadline);
                        receipt.commitSent = mail->ackDeadline.has_value();
                        receipt.candidates = turns->candidates();
                    }
                    if (!receipt.json.is_object())
                        receipt.failure = WaitReason::Network;
                    const auto &error = field(receipt.json, "error");
                    if (type.is_null() && error.is_object()) // HTTP-style error envelope on the socket.
                        receipt.failure = permanentError(error).value_or(WaitReason::Network);
                    else if (type == "error" || (mode == Read::Active && operationsLive &&
                                            type == "conversation.item.input_audio_transcription.failed" &&
                                            turns->eligibleFailure(receipt.json, receipt.received))) {
                        receipt.failure = permanentError(error);
                        if (!receipt.failure && type == "error") {
                            const bool invalid = field(error, "type") == "invalid_request_error" ||
                                                 field(error, "code") == "invalid_value" ||
                                                 field(error, "code") == "invalid_parameter";
                            const auto *param = field(error, "param").get_ptr<const std::string *>();
                            const bool configuration = mode == Read::Updated ||
                                                       field(error, "event_id") == "configure" ||
                                                       (param && param->starts_with("session."));
                            receipt.failure =
                                configuration && invalid ? WaitReason::Configuration : WaitReason::Network;
                        }
                    }
                    if (mode == Read::Updated && type == "session.updated") {
                        if (!updateStarted)
                            receipt.failure = WaitReason::Network;
                        else if (!accepted(field(receipt.json, "session"), model, language))
                            receipt.failure = WaitReason::Configuration;
                    }
                }
            }
            event.data.clear();
        }
        if (event.stage == net::Stage::Headers && httpAccessFailure(event.status))
            receipt.failure = httpAccessFailure(event.status);
        if (receipt.failure || event.stage == net::Stage::Failed || event.stage == net::Stage::Released) {
            std::lock_guard lock(mail->mutex);
            mail->gateClosed = true;
        }
        if (receipt.failure && requiresCloudRepair(*receipt.failure))
            inbox.observeCloudRepair(run, *receipt.failure);
        std::lock_guard lock(mail->mutex);
        mail->receipts.push_back(std::move(receipt));
        mail->changed.notify_one();
    }
};
} // namespace
struct RealtimeTranscriber::Impl {
    ResultInbox &inbox;
    net::Transport &wire;
    const PrepareRoute config;
    Clock clock;
    std::shared_ptr<Mail> mail = std::make_shared<Mail>();
    std::shared_ptr<RealtimeTurnMap> turns;
    std::shared_ptr<Receiver> receiver;
    enum class Phase { Send, Headers, Http, Created, Updated, Active, Closing } phase = Phase::Send;
    net::Transfer id{};
    TimePoint handshakeDeadline;
    std::optional<TimePoint> retry;
    bool writing{};
    size_t writeSize{}, writingPcm{};
    uint64_t seq{}, consumed{}, written{};
    std::optional<Turn> current, pending;
    std::optional<PcmBlock> block;
    size_t offset{};
    QByteArray packet;
    std::optional<SourcePosition> lastSource;
    bool ended{}, drained{};

    std::thread worker;
    Impl(ResultInbox &i, net::Transport &w, PrepareRoute p, Clock c, Wall wall)
        : inbox(i), wire(w), config(std::move(p)), clock(std::move(c)),
          turns(std::make_shared<RealtimeTurnMap>(inbox)),
          receiver(new Receiver{inbox, config.run, clock, std::move(wall), mail, turns}),
          handshakeDeadline(clock() + 10s), worker([this] { loop(); }) {}
    void close() {
        if (phase == Phase::Closing)
            return;
        {
            std::lock_guard lock(mail->mutex);
            mail->cancel = true;
        }
        phase = Phase::Closing;
        receiver->headers.store(0);
        receiver->reading.store(0);
        if (id)
            wire.cancel(id);
    }
    // The mailbox lock keeps the unassigned block tail and producer FIFO in one snapshot.
    std::optional<InputLoss> inputLoss(GapReason reason, bool reportEmpty = false) const {
        InputLoss loss{reason};
        // The consumed prefix has already been published or belongs to an opened turn's Gap.
        auto frontier = lastSource;
        if (current) {
            const auto &s = current->source;
            frontier = SourcePosition{s.epoch, s.sampleRate, s.endFrame, s.endTime};
        }
        auto add = [&](SourceSpan s) {
            if (!s.sampleRate || s.beginFrame >= s.endFrame)
                return;
            if (frontier && s.epoch == frontier->epoch && s.sampleRate == frontier->sampleRate &&
                s.beginFrame < frontier->frame) {
                s.beginFrame = frontier->frame;
                s.beginTime = frontier->time;
            }
            if (s.beginFrame < s.endFrame)
                loss.observed.push_back(s);
        };
        if (block)
            add(block->source);
        for (const auto &entry : mail->fifo)
            if (auto pcm = std::get_if<PcmBlock>(&entry))
                add(pcm->source);
        if (mail->rejected)
            add(*mail->rejected);
        std::ranges::sort(loss.observed, {}, [](const SourceSpan &s) {
            return std::tuple{s.epoch, s.sampleRate, s.beginFrame};
        });
        std::vector<SourceSpan> merged;
        for (const auto &s : loss.observed) {
            if (merged.empty() || s.epoch != merged.back().epoch ||
                s.sampleRate != merged.back().sampleRate || s.beginFrame > merged.back().endFrame)
                merged.push_back(s);
            else if (s.endFrame > merged.back().endFrame) {
                merged.back().endFrame = s.endFrame;
                merged.back().endTime = s.endTime;
            }
        }
        loss.observed = std::move(merged);
        if (loss.observed.empty() && !reportEmpty)
            return {};
        return loss;
    }
    void fail(WaitReason reason, GapReason gap = GapReason::ResultUnknown, std::optional<TimePoint> received = {}) {
        std::optional<InputLoss> lost;
        {
            std::lock_guard lock(mail->mutex);
            mail->gateClosed = true;
            const bool inputFault = gap == GapReason::QueueDropped || gap == GapReason::InputDiscontinuity;
            lost = inputLoss(inputFault ? gap : GapReason::QueueDropped, inputFault && !current && !pending);
        }
        turns->abandon(gap);
        if (current)
            inbox.publish(Gap{current->key, current->source, gap});
        if (pending)
            inbox.publish(Gap{pending->key, pending->source, gap});
        inbox.post(Failed{config.run, reason, retry, std::move(lost), received});
        close();
    }
    net::Admit admission() {
        return [gate = net::admission(inbox, config.run), m = mail, t = turns,
                now = clock, metrics=&inbox.metrics()](net::Lane lane, const auto &initiate) {
            bool started = false;
            gate(lane, [&] {
                std::lock_guard lock(m->mutex);
                if (m->cancel || m->overflow || m->gateClosed)
                    return;
                if (m->write != Mail::Write::None) {
                    m->writeDeadline = now() + 3s;
                    if (m->write == Mail::Write::Commit) {
                        m->ackDeadline = m->writeDeadline;
                        Measurement event{Milestone::Request,m->commitTurn->key,m->commitTurn->source};
                        event.observed=now();
                        metrics->record(event);
                    }
                    if (m->write == Mail::Write::Update)
                        m->updateStarted = true;
                    if (m->write == Mail::Write::Append)
                        t->markSent(m->appendSeq);
                }
                initiate();
                started = true;
                m->changed.notify_one();
            });
            return started;
        };
    }
    void prepare() {
        auto spec = findModel(config.route, config.model);
        if (config.route != Route::CloudRealtime || !spec || !spec->supports(config.language))
            return fail(WaitReason::Configuration);
        if (!net::validToken(config.cloudKey))
            return fail(WaitReason::Credentials);
        receiver->config = update(*spec, config.language);
        receiver->model = config.model;
        receiver->language = config.language;
        bool allowed = inbox.initiatePreparation(config.run, [&] {
            std::lock_guard lock(mail->mutex);
            id = wire.start(net::RealtimeRequest{config.cloudKey, admission()},
                            [weak = std::weak_ptr(receiver)](net::Transfer t, net::Event e) {
                                if (auto r = weak.lock())
                                    r->receive(t, std::move(e));
                            });
            mail->transfer = id;
        });
        if (!allowed)
            close();
        else if (!id)
            fail(WaitReason::Network);
    }
    void write(const Json &message, Mail::Write kind) {
        auto s = message.dump();
        auto bytes = std::make_shared<net::Bytes>(s.begin(), s.end());
        writeSize = bytes->size();
        writing = true;
        {
            std::lock_guard lock(mail->mutex);
            mail->write = kind;
            if (kind == Mail::Write::Commit) mail->commitTurn=pending;
            mail->expectedWriteSize = writeSize;
            if (kind == Mail::Write::Append)
                mail->appendSeq = current->key.seq;
        }
        wire.write(id, std::move(bytes),
                   kind == Mail::Write::Update ? net::Lane::Preparation : net::Lane::Audio);
    }
    void read(Read mode) {
        receiver->expect(id, mode);
        wire.read(id);
    }
    void event(Receipt receipt) {
        auto &e = receipt.event;
        if (!id || receipt.transfer != id)
            return;
        const auto failReceipt = [&](WaitReason reason, GapReason gap = GapReason::ResultUnknown) {
            fail(reason, gap, receipt.received);
        };
        if (e.stage == net::Stage::Released) {
            id = 0;
            if (phase != Phase::Closing)
                failReceipt(WaitReason::Network);
            return;
        }
        if (phase == Phase::Closing)
            return;
        if (receipt.failure) {
            const auto &error = field(receipt.json, "error");
            if (pending && field(error, "event_id") == "commit-" + std::to_string(pending->key.seq) &&
                (field(error, "code") == "input_audio_buffer_commit_empty" ||
                 field(error, "code") == "input_audio_buffer_commit_too_small")) {
                inbox.publish(Gap{pending->key, pending->source, GapReason::RecognitionFailed});
                pending.reset();
            }
            return failReceipt(*receipt.failure);
        }
        if (e.stage == net::Stage::Failed)
            return failReceipt(e.error == ERROR_WINHTTP_SECURE_FAILURE ? WaitReason::Certificate
                                                                : WaitReason::Network);
        if (e.stage == net::Stage::Sent && phase == Phase::Send) {
            phase = Phase::Headers;
            receiver->headers.store(id);
            wire.headers(id);
        } else if (e.stage == net::Stage::Headers && phase == Phase::Headers) {
            retry = receipt.retry;
            if (auto reason = httpAccessFailure(e.status))
                return failReceipt(*reason);
            phase = Phase::Http;
            read(Read::Http);
        } else if (e.stage == net::Stage::Upgraded && phase == Phase::Headers) {
            if (e.status != 101)
                return failReceipt(WaitReason::Network);
            phase = Phase::Created;
            read(Read::Created);
        } else if (e.stage == net::Stage::Written && writing) {
            if (e.count != writeSize)
                return failReceipt(WaitReason::Network);
            writing = false;
            {
                std::lock_guard lock(mail->mutex);
                mail->write = Mail::Write::None;
                mail->writeDeadline.reset();
            }
            if (writingPcm) {
                written += writingPcm / 2;
                std::lock_guard lock(mail->mutex);
                mail->writtenBytes(inbox.metrics(),writingPcm);
                writingPcm = 0;
            }
        } else if (e.stage == net::Stage::Data) {
            if (phase == Phase::Http)
                return read(Read::Http);
            const auto &type = field(receipt.json, "type");
            if (phase == Phase::Created && type == "session.created") {
                phase = Phase::Updated;
                write(receiver->config, Mail::Write::Update);
            } else if (phase == Phase::Updated && type == "session.updated") {
                phase = Phase::Active;
                inbox.post(RouteReady{config.run, receipt.received});
            }
            if (phase == Phase::Active) {
                if (!turns->message(receipt.json, current, pending, receipt.candidates, receipt.commitSent,
                                    receipt.received))
                    return failReceipt(WaitReason::Network, GapReason::ProtocolViolation);
                if (!pending) {
                    std::lock_guard lock(mail->mutex);
                    mail->ackDeadline.reset();
                }
            }
            read(phase == Phase::Created   ? Read::Created
                 : phase == Phase::Updated ? Read::Updated
                                           : Read::Active);
        }
    }
    void append() {
        writingPcm = size_t(packet.size());
        const auto encoded = packet.toBase64().toStdString();
        if (!current->nonzero)
            current->nonzero = std::any_of(packet.begin(), packet.end(), [](char c) { return c != 0; });
        turns->audioProgress(*current, clock());
        packet.clear();
        write({{"type", "input_audio_buffer.append"},
               {"audio", encoded},
               {"event_id", "append-" + std::to_string(consumed)}},
              Mail::Write::Append);
    }
    bool continuous(const PcmBlock &b) const {
        if (consumed != b.begin24 || b.begin24 < b.origin.targetSample ||
            b.size / 2 > UINT64_MAX - b.begin24 || !b.source.sampleRate ||
            b.origin.sourceFrame > b.source.beginFrame || b.source.beginFrame > b.source.endFrame)
            return false;
        if (!lastSource)
            return true;
        if (lastSource->epoch != b.source.epoch || lastSource->sampleRate != b.source.sampleRate ||
            lastSource->frame > b.source.beginFrame)
            return false;
        // An idle interval may resume at a later device position with its own resampler anchor.
        return lastSource->frame == b.source.beginFrame ||
               (!current && b.origin.targetSample == b.begin24 &&
                b.origin.sourceFrame == b.source.beginFrame);
    }
    bool takeBlock(std::unique_lock<std::mutex> &lock) {
        auto &b = *block;
        const size_t size = b.size;
        if (!offset && !continuous(b)) {
            lock.unlock();
            fail(WaitReason::Network, GapReason::InputDiscontinuity);
            lock.lock();
            return true;
        }
        if (!current) {
            current = Turn{{config.run, ++seq}, b.source};
            current->source.endFrame = b.source.beginFrame;
            current->source.endTime = b.source.beginTime;
            Open open{current->key,
                      {b.source.epoch, b.source.sampleRate, b.source.beginFrame, b.source.beginTime},
                      config.language};
            lock.unlock();
            if (!inbox.publish(std::move(open)))
                close();
            lock.lock();
            if (phase == Phase::Closing || mail->cancel)
                return true;
        }
        auto &piece = *b.pieces.front();
        auto count = piece.size();
        packet.append(reinterpret_cast<const char *>(piece.data()), count);
        b.pieces.pop_front();
        offset += count;
        consumed += count / 2;
        // Partial packets retain the processor's continuous source/target anchor, including after idle.
        uint64_t frame = b.source.endFrame;
        auto time = b.source.endTime;
        if (offset < size) {
            const auto delta = consumed - b.origin.targetSample;
            const auto end = b.source.endFrame - b.origin.sourceFrame;
            const auto whole = delta / 24000, remainder = delta % 24000 * b.source.sampleRate / 24000;
            auto scaled = whole > end / b.source.sampleRate ? end : whole * b.source.sampleRate;
            scaled += std::min(remainder, end - scaled);
            frame = std::max(b.source.beginFrame, b.origin.sourceFrame + scaled);
            time = b.source.beginTime;
            if (time && frame != b.source.beginFrame) {
                time->qpc100ns +=
                    static_cast<int64_t>((frame - b.source.beginFrame) * 10000000 / b.source.sampleRate);
                time->estimated = true;
            }
        }
        current->source.endFrame = frame;
        current->source.endTime = time;
        if (offset == size) {
            lastSource = SourcePosition{b.source.epoch, b.source.sampleRate, frame, time};
            block.reset();
            offset = 0;
            mail->consumedRecord(inbox.metrics());
        }
        if (size_t(packet.size()) == packetSize) {
            lock.unlock();
            append();
            lock.lock();
        }
        return true;
    }
    bool pump(std::unique_lock<std::mutex> &lock) {
        if (phase != Phase::Active || writing)
            return false;
        if (block)
            return takeBlock(lock);
        if (mail->fifo.empty())
            return false;
        auto &front = mail->fifo.front();
        if (auto audio = std::get_if<PcmBlock>(&front)) {
            block = std::move(*audio);
            mail->fifo.pop_front();
            return true;
        }
        const auto *cut = std::get_if<audio::Cut>(&front);
        if (cut && cut->end24 != consumed) {
            lock.unlock();
            fail(WaitReason::Network, GapReason::InputDiscontinuity);
            lock.lock();
            return true;
        }
        if (current) {
            if (!packet.isEmpty()) {
                lock.unlock();
                append();
                lock.lock();
                return true;
            }
            if (pending)
                return false;
            if (written != consumed) {
                lock.unlock();
                fail(WaitReason::Network, GapReason::InputDiscontinuity);
                lock.lock();
                return true;
            }
            pending = std::exchange(current, {});
            std::optional<InputLoss> unassigned;
            if (seq == RealtimeTurnMap::connectionTurnLimit) {
                // This Cut reserves the final server identity. No subsequent turn enters this connection.
                // A real EndOfInput remains observable at the shared intake even while finals settle.
                mail->rotating = true;
                unassigned = inputLoss(GapReason::QueueDropped);
                mail->fifo.clear();
                mail->clearMetrics(inbox.metrics());
            }
            auto command = Json{{"type", "input_audio_buffer.commit"},
                                {"event_id", "commit-" + std::to_string(pending->key.seq)}};
            lock.unlock();
            if (unassigned)
                inbox.post(UnassignedInput{config.run, std::move(*unassigned)});
            write(command, Mail::Write::Commit);
            lock.lock();
            return true;
        }
        if (!cut)
            ended = true;
        mail->fifo.pop_front();
        mail->consumedRecord(inbox.metrics());
        return true;
    }
    void loop() {
        prepare();
        std::unique_lock lock(mail->mutex);
        for (;;) {
            auto now = clock();
            std::optional<TimePoint> next = mail->deadline;
            if (phase != Phase::Closing) {
                if (mail->cancel || (next && now >= *next)) {
                    lock.unlock();
                    inbox.checkDeadline(config.run);
                    close();
                    lock.lock();
                    continue;
                }
                // Settle queued transport receipts in receive-time order. A UI revoke or drain
                // deadline above always wins, including over an on-time but unpublished result.
                if (mail->ingress && mail->receipts.empty()) {
                    if (next)
                        mail->changed.wait_for(lock, *next - clock());
                    else
                        mail->changed.wait(lock);
                    continue;
                }
                auto protocolTime = mail->receipts.empty() ? now : mail->receipts.front().received;
                auto turnDeadline = turns->deadline();
                if (protocolTime >= turnDeadline && turnDeadline != TimePoint::max()) {
                    lock.unlock();
                    if (!turns->expire(protocolTime))
                        fail(WaitReason::Network, GapReason::ProtocolViolation, turnDeadline);
                    lock.lock();
                    continue;
                }
                if (turnDeadline != TimePoint::max())
                    next = std::min(next.value_or(turnDeadline), turnDeadline);
                if (mail->overflow) {
                    lock.unlock();
                    fail(WaitReason::Network, GapReason::QueueDropped);
                    lock.lock();
                    continue;
                }
                if (mail->ackDeadline)
                    next = std::min(next.value_or(*mail->ackDeadline), *mail->ackDeadline);
                if (phase != Phase::Active)
                    next = std::min(next.value_or(handshakeDeadline), handshakeDeadline);
                if (mail->writeDeadline)
                    next = std::min(next.value_or(*mail->writeDeadline), *mail->writeDeadline);
                if (next && protocolTime >= *next) {
                    lock.unlock();
                    fail(WaitReason::Network, GapReason::ResultUnknown, next);
                    lock.lock();
                    continue;
                }
            } else {
                mail->fifo.clear();
                mail->clearMetrics(inbox.metrics());
                block.reset();
                packet.clear();
                if (!id)
                    break;
            }
            if (!mail->receipts.empty()) {
                auto r = std::move(mail->receipts.front());
                mail->receipts.pop_front();
                lock.unlock();
                event(std::move(r));
                lock.lock();
                continue;
            }
            if (phase == Phase::Active && mail->rotating && !writing && !pending && turns->empty()) {
                if (!mail->deadline) {
                    lock.unlock();
                    fail(WaitReason::Network);
                    lock.lock();
                    continue;
                }
                ended = mail->ended;
            }
            if (pump(lock))
                continue;
            if (phase == Phase::Active && !drained && ended && !pending && turns->empty() && !writing &&
                mail->deadline) {
                drained = true;
                lock.unlock();
                inbox.drained(config.run);
                lock.lock();
                continue;
            }
            if (next && phase != Phase::Closing)
                mail->changed.wait_for(lock, *next - clock());
            else
                mail->changed.wait(lock);
        }
        mail->cancel = true;
        mail->receipts.clear();
        lock.unlock();
        receiver.reset();
        turns.reset();
        inbox.post(Released{config.run, Owner::Route});
    }
};
RealtimeTranscriber::RealtimeTranscriber(ResultInbox &i, net::Transport &t, PrepareRoute p, Clock c, Wall w)
    : d(std::make_unique<Impl>(i, t, std::move(p), std::move(c), std::move(w))) {}
RealtimeTranscriber::~RealtimeTranscriber() {
    cancel(d->config.run);
    d->worker.join();
}
void RealtimeTranscriber::cutAndDrain(CutAndDrain cut) {
    std::lock_guard lock(d->mail->mutex);
    if (cut.run == d->config.run && !d->mail->deadline) {
        d->mail->deadline = cut.deadline;
        d->mail->changed.notify_one();
    }
}
void RealtimeTranscriber::cancel(RunKey run) {
    std::lock_guard lock(d->mail->mutex);
    if (run == d->config.run) {
        d->mail->cancel = true;
        d->mail->changed.notify_one();
    }
}
void RealtimeTranscriber::enqueue(audio::Audio24 audio) {
    auto &m = *d->mail;
    std::lock_guard lock(m.mutex);
    if (audio.run != d->config.run || m.cancel || m.ended || m.overflow || m.rotating || m.gateClosed)
        return;
    auto size = audio.pcm16le ? audio.pcm16le->size() : 0;
    if (!size)
        return;
    if (size % 2 || size > pcmLimit - m.pcmBytes || m.records == fifoLimit) {
        m.rejected = audio.source;
        m.overflow = true;
    } else {
        if(!m.cutSource) m.cutSource=audio.source;
        m.cutSource->endFrame=audio.source.endFrame;
        m.cutSource->endTime=audio.source.endTime;
        m.pcmBytes += size;
        ++m.records;
        m.fifo.emplace_back(std::in_place_type<PcmBlock>, std::move(audio), m.packetFill);
        m.accepted(d->inbox.metrics(),size);
    }
    m.changed.notify_one();
}
void RealtimeTranscriber::enqueue(audio::Cut cut) {
    auto &m = *d->mail;
    std::lock_guard lock(m.mutex);
    if (cut.run != d->config.run || m.cancel || m.ended || m.overflow || m.rotating || m.gateClosed)
        return;
    if (m.records == fifoLimit)
        m.overflow = true;
    else {
        ++m.records;
        m.packetFill = 0;
        m.recordCut(cut.run,d->inbox.metrics(),d->clock());
        m.fifo.push_back(cut);
        m.accepted(d->inbox.metrics());
    }
    m.changed.notify_one();
}
void RealtimeTranscriber::end(audio::EndOfInput end) {
    auto &m = *d->mail;
    std::lock_guard lock(m.mutex);
    if (end.run != d->config.run || m.cancel || m.ended || m.overflow)
        return;
    m.ended = true;
    if (m.records == fifoLimit)
        m.overflow = true;
    else {
        ++m.records;
        m.recordCut(end.run,d->inbox.metrics(),d->clock());
        m.fifo.push_back(std::move(end));
        m.accepted(d->inbox.metrics());
    }
    m.changed.notify_one();
}
void RealtimeTranscriber::clockChanged() {
    std::lock_guard lock(d->mail->mutex);
    d->mail->changed.notify_one();
}
} // namespace myasr::cloud
