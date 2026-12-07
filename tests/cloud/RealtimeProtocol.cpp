#include "core/SessionController.h"
#include "audio/Segmenter.h"
#include "cloud/RealtimeTurnMap.h"
#include "../support/FakeTransport.h"
#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <iostream>
#include <thread>
#include "cloud/RealtimeTranscriber.h"
using namespace myasr;
using namespace myasr::core;
using namespace std::chrono_literals;
using Json = QJsonObject;
void check(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
struct Wire : net::Transport {
    std::mutex mutex;
    net::Sink sink;
    net::RealtimeRequest request;
    std::vector<QByteArray> sent;
    std::vector<net::Lane> lanes;
    std::atomic_bool holdRead{}, holdHeaders{}, deferWrite{};
    std::function<void()> waitingWrite;
    std::atomic_uint starts{}, headersCount{}, reads{}, writes{}, closes{};
    net::Transfer start(net::Request r, net::Sink s) override {
        request = std::get<net::RealtimeRequest>(std::move(r));
        sink = std::move(s);
        ++starts;
        return 1;
    }
    void headers(net::Transfer) override {
        ++headersCount;
        holdHeaders.wait(true);
    }
    void read(net::Transfer) override {
        const bool pause = holdRead.load();
        ++reads;
        if (pause)
            holdRead.wait(true);
    }
    void resume() {
        holdRead = false;
        holdRead.notify_all();
        holdHeaders = false;
        holdHeaders.notify_all();
    }
    void write(net::Transfer, net::Buffer b, net::Lane lane) override {
        auto start = [this, b, lane] {
            request.admit(lane, [&] {
                std::lock_guard lock(mutex);
                sent.emplace_back(reinterpret_cast<const char *>(b->data()), b->size());
                lanes.push_back(lane);
                ++writes;
            });
        };
        std::lock_guard lock(mutex);
        check(!waitingWrite, "multiple writes waiting for native initiation");
        waitingWrite = std::move(start);
    }
    bool pendingWrite() {
        std::lock_guard lock(mutex);
        return bool(waitingWrite);
    }
    void initiateWrite() {
        std::function<void()> fn;
        {
            std::lock_guard lock(mutex);
            fn = std::move(waitingWrite);
        }
        fn();
    }
    void cancel(net::Transfer id) override {
        ++closes;
        sink(id, {net::Stage::Released});
    }
    void stage(net::Stage stage, unsigned status = 0) {
        net::Event e{stage};
        e.status = status;
        sink(1, std::move(e));
    }
    QByteArray payload(unsigned n) {
        std::lock_guard lock(mutex);
        return sent.at(n);
    }
    void written(unsigned n) {
        net::Event e{net::Stage::Written};
        e.count = unsigned(payload(n).size());
        sink(1, std::move(e));
    }
    void data(QByteArray b, net::Frame frame) {
        net::Event e{net::Stage::Data};
        e.data.assign(b.begin(), b.end());
        e.frame = frame;
        sink(1, std::move(e));
    }
};
thread_local bool holdSinkClock{};
struct Fixture {
    bool fast{};
    std::atomic_bool sampled{}, releaseClock{}, advanced{};
    std::atomic_int millis{};
    Clock clock = [this] {
        auto t = millis.load();
        if (holdSinkClock) {
            sampled = true;
            sampled.notify_all();
            releaseClock.wait(false);
        } else if (t == 3000) {
            advanced = true;
            advanced.notify_all();
        }
        return TimePoint{} + std::chrono::milliseconds(t);
    };
    SessionController app{clock, [] {}};
    SessionSettings settings;
    RunKey run;
    Wire wire;
    std::unique_ptr<cloud::RealtimeTranscriber> worker;
    unsigned consumedReads{}, nextWrite{};
    uint64_t samples{};
    std::optional<ScheduleRetry> retry;
    std::vector<GapReason> gaps;
    std::vector<ReportGap> reports;
    Fixture(std::string model = "gpt-live-transcribe") {
        settings.route = Route::CloudRealtime;
        settings.realtimeModel = model;
        settings.cloudKey = "fixture";
        app.dispatch(SettingsLoaded{settings});
        app.dispatch(DesktopAvailable{true});
        run = *app.snapshot().run;
        app.dispatch(EndpointReady{run, {1, 48000, 1, SampleEncoding::Float, 32, 32, 0, 4}});
        app.dispatch(ProcessorReady{run});
        worker = std::make_unique<cloud::RealtimeTranscriber>(
            app.inbox(), wire, PrepareRoute{run, settings.route, model, "ja", "fixture"}, clock);
        until([&] { return wire.starts == 1; });
    }
    ~Fixture() { wire.resume(); }
    void apply(Effects effects) {
        for (auto &e : effects) {
            if (auto c = std::get_if<CancelRun>(&e))
                worker->cancel(c->run);
            if (auto c = std::get_if<CutAndDrain>(&e))
                worker->cutAndDrain(*c);
            if (auto r = std::get_if<ScheduleRetry>(&e))
                retry = *r;
            if (auto g = std::get_if<ReportGap>(&e)) {
                gaps.push_back(g->reason);
                reports.push_back(*g);
            }
        }
    }
    template <class F> void until(F predicate) {
        auto limit = std::chrono::steady_clock::now() + 3s;
        while (!predicate()) {
            if (!wire.deferWrite && wire.pendingWrite())
                wire.initiateWrite();
            apply(app.consumeBatch());
            check(std::chrono::steady_clock::now() < limit, "timed out waiting for protocol");
            if (fast)
                std::this_thread::yield();
            else
                std::this_thread::sleep_for(1ms);
        }
    }
    void advance(int ms) {
        millis += ms;
        worker->clockChanged();
    }
    void frame(QByteArray b, net::Frame frame = net::Frame::Text) {
        until([&] { return wire.reads > consumedReads; });
        ++consumedReads;
        wire.data(b, frame);
    }
    void message(Json j) { frame(QJsonDocument(j).toJson(QJsonDocument::Compact)); }
    Json write(QString type, bool finish = true) {
        until([&] { return wire.writes > nextWrite; });
        auto result = QJsonDocument::fromJson(wire.payload(nextWrite)).object();
        check(result["type"] == type, "outgoing event type");
        if (finish)
            wire.written(nextWrite);
        ++nextWrite;
        return result;
    }
    void headers() {
        wire.stage(net::Stage::Sent);
        until([&] { return wire.headersCount == 1; });
    }
    Json configure() {
        headers();
        wire.stage(net::Stage::Upgraded, 101);
        message({{"type", "session.created"}});
        auto session = write("session.update")["session"].toObject();
        auto input = session["audio"].toObject()["input"].toObject();
        check(session["type"] == "transcription" && input["turn_detection"].isNull() &&
                  input["format"].toObject() == Json{{"type", "audio/pcm"}, {"rate", 24000}},
              "explicit format");
        auto transcription = input["transcription"].toObject();
        Json want{{"model", QString::fromStdString(settings.realtimeModel)}};
        if (settings.realtimeModel == "gpt-live-transcribe")
            want["languages"] = QJsonArray{"ja"};
        else
            want["language"] = "ja";
        check(transcription == want && wire.lanes.at(0) == net::Lane::Preparation, "model fields and lane");
        check(app.snapshot().phase == Phase::Preparing, "created cannot start capture");
        return session;
    }
    void feed(size_t n, bool zero = false) {
        auto begin = samples;
        samples += n;
        auto data = std::make_shared<std::vector<std::byte>>(n * 2);
        if (!zero)
            for (size_t i = 0; i < data->size(); ++i)
                (*data)[i] = std::byte(1 + i % 251);
        SourceSpan span{1, 48000, 100 + 2 * begin, 100 + 2 * samples};
        app.inbox().publishCapture(run, {1, 48000, span.endFrame}, [] {});
        worker->enqueue(audio::Audio24{run, span, begin, data, {100, 0}});
    }
    void cut() { worker->enqueue(audio::Cut{run, samples, audio::CutReason::Window}); }
    void ack(QString id) { message({{"type", "input_audio_buffer.committed"}, {"item_id", id}}); }
    QByteArray append(bool finish = true) {
        auto b = write("input_audio_buffer.append", finish)["audio"].toString().toLatin1();
        return QByteArray::fromBase64(b, QByteArray::AbortOnBase64DecodingErrors);
    }
    Json item(QString id, QString kind, QString value, QString event = {}) {
        Json j{{"type", "conversation.item.input_audio_transcription." + kind},
               {"item_id", id},
               {"content_index", 0}};
        if (kind == "completed")
            j["transcript"] = value;
        else if (kind == "delta")
            j["delta"] = value;
        if (!event.isEmpty())
            j["event_id"] = event;
        return j;
    }
    void committed(QString id, bool zero = false) {
        feed(2400, zero);
        cut();
        append();
        write("input_audio_buffer.commit");
        ack(id);
    }
    void draft(std::string expected) {
        until([&] {
            auto c = app.snapshot().captions;
            return c.main && c.main->draft && c.main->text == expected;
        });
    }
    void locked() {
        apply(app.dispatch(DesktopAvailable{false}));
        wire.resume();
    }
    void releaseOthers() {
        for (auto owner : {Owner::Endpoint, Owner::Processor})
            apply(app.dispatch(Released{run, owner}));
        until([&] { return app.snapshot().outstandingOwners == 0; });
    }
    void freeze() {
        settings.language = "en";
        apply(app.dispatch(SettingsCommitted{1, 1, settings}));
        check(app.snapshot().phase == Phase::Draining, "active save must drain");
    }
    void end() {
        check(app.inbox().captureEnd(run, [](auto) {}), "capture end");
        check(app.inbox().endOfInput(run, [&](auto cutoff) { worker->end({run, cutoff}); }),
              "processor end");
    }
    void ready() {
        message({{"type", "session.updated"}, {"session", configure()}});
        until([&] { return app.snapshot().phase == Phase::Starting; });
        app.dispatch(Started{run});
    }
};
void handshake() {
    for (auto model : {"gpt-live-transcribe", "gpt-realtime-whisper"}) {
        Fixture f(model);
        f.ready();
    }
    struct EchoCase {
        Json transcription;
        Json inputOverrides;
        bool accepted;
    };
    const std::vector<EchoCase> cases{
        {{{"language", "ja"}}, {}, true},
        {{{"languages", QJsonArray{"ja"}}}, {}, true},
        {{{"language", "ja"}, {"languages", QJsonArray{"ja"}}}, {}, true},
        {{{"language", "en"}}, {}, false},
        {{{"languages", QJsonArray{"ja", "en"}}}, {}, false},
        {{{"language", "ja"}, {"languages", QJsonArray{"en"}}}, {}, false},
        {{{"language", "ja"}, {"model", "wrong"}}, {}, false},
        {{{"language", "ja"}}, {{"format", Json{{"type", "audio/pcm"}, {"rate", 16000}}}}, false},
        {{{"language", "ja"}}, {{"turn_detection", Json{{"type", "server_vad"}}}}, false},
        {{}, {}, false},
        {{{"languages", QJsonArray{}}}, {}, false},
        {{{"languages", "ja"}}, {}, false},
    };
    for (auto model : {"gpt-live-transcribe", "gpt-realtime-whisper"}) {
        for (const auto &test : cases) {
            Fixture f(model);
            auto s = f.configure();
            auto audio = s["audio"].toObject();
            auto input = audio["input"].toObject();
            Json transcription{{"model", model}};
            for (auto it = test.transcription.begin(); it != test.transcription.end(); ++it)
                transcription[it.key()] = it.value();
            for (auto it = test.inputOverrides.begin(); it != test.inputOverrides.end(); ++it)
                input[it.key()] = it.value();
            input["transcription"] = transcription;
            audio["input"] = input;
            s["audio"] = audio;
            f.message({{"type", "session.updated"}, {"session", s}});
            if (test.accepted)
                f.until([&] { return f.app.snapshot().phase == Phase::Starting; });
            else
                f.until([&] { return f.app.snapshot().wait == WaitReason::Configuration; });
        }
    }
    {
        Fixture defaults;
        auto s = defaults.configure();
        auto a = s["audio"].toObject();
        auto i = a["input"].toObject();
        i.remove("turn_detection");
        i["extra"] = true;
        a["input"] = i;
        s["audio"] = a;
        defaults.message({{"type", "session.updated"}, {"session", s}});
        defaults.until([&] { return defaults.app.snapshot().phase == Phase::Starting; });
    }
    Fixture bad;
    auto s = bad.configure();
    s.remove("audio");
    bad.message({{"type", "session.updated"}, {"session", s}});
    bad.until([&] { return bad.app.snapshot().wait == WaitReason::Configuration; });
    Fixture slow;
    slow.advance(9900);
    slow.configure();
    slow.advance(100);
    slow.until([&] { return slow.retry.has_value(); });
}
void sending() {
    Fixture f;
    f.ready();
    f.feed(2401);
    f.cut();
    f.cut();
    f.feed(2400);
    f.cut();
    f.feed(2400);
    QByteArray first = f.append();
    QByteArray tail = f.append();
    check(first.size() == 4800 && tail.size() == 2, "100ms and real tail");
    QByteArray all = first + tail;
    for (int i = 0; i < all.size(); ++i)
        check((unsigned char)all[i] == 1 + i % 251, "raw PCM bytes");
    auto commit = f.write("input_audio_buffer.commit", false);
    check(!commit["event_id"].toString().isEmpty(), "commit identifier");
    f.ack("A");
    f.until([&] { return f.wire.reads > f.consumedReads; });
    check(f.wire.writes == 4, "ACK cannot release active write");
    f.wire.written(3);
    f.append();
    auto b = f.write("input_audio_buffer.commit");
    check(b["event_id"] != commit["event_id"], "unique commit id");
    f.append();
    Fixture slow;
    slow.ready();
    for (int i = 0; i < 3; ++i) {
        slow.feed(2400);
        slow.cut();
    }
    slow.append();
    slow.write("input_audio_buffer.commit");
    slow.append();
    slow.advance(3000);
    slow.until([&] { return slow.retry.has_value(); });
    check(slow.wire.writes == 4, "second boundary blocks third append");
}
void results() {
    Fixture f;
    f.ready();
    f.feed(2400);
    f.append();
    auto raw = QJsonDocument(f.item("A", "delta", "日")).toJson(QJsonDocument::Compact);
    auto split = raw.indexOf("日") + 1;
    check(split > 0, "UTF8 fixture");
    f.frame(raw.left(split), net::Frame::TextFragment);
    f.frame(raw.mid(split));
    f.draft("日");
    f.message(f.item("A", "delta", "ね"));
    f.message(f.item("A", "delta", "ね"));
    f.message(f.item("A", "delta", "。", "same"));
    f.message(f.item("A", "delta", "。", "same"));
    f.draft("日ねね。");
    f.cut();
    f.write("input_audio_buffer.commit");
    f.ack("A");
    f.committed("B");
    f.message(f.item("B", "completed", "はい"));
    f.message(f.item("A", "completed", "別文"));
    f.message(f.item("A", "completed", "repeat"));
    f.message(f.item("A", "delta", "late"));
    f.ack("A");
    f.until([&] { return f.app.history().entries().size() == 2; });
    auto &history = f.app.history().entries();
    check(history[0].originalUtf8 == "別文" && history[1].originalUtf8 == "はい" &&
              history[0].sourceSpan.beginFrame == 100 && history[0].sourceSpan.endFrame == 4900,
          "ordered mapped authority");
    f.feed(2400);
    f.append();
    f.message(f.item("C", "completed", "はい"));
    f.cut();
    f.write("input_audio_buffer.commit");
    f.ack("C");
    f.until([&] { return history.size() == 3; });
    check(history[2].originalUtf8 == "はい" && history[2].origin.seq == 3,
          "same text retained and early final");
    f.committed("zero", true);
    f.message(f.item("zero", "delta", "noise"));
    f.message(f.item("zero", "completed", "noise"));
    f.committed("after");
    f.message(f.item("after", "completed", "next"));
    f.until([&] { return history.size() >= 4; });
    check(history.size() == 4 && history.back().origin.seq == 5, "silent turn terminal");
    Fixture slow;
    slow.ready();
    slow.committed("A");
    slow.committed("B");
    slow.message(slow.item("B", "completed", "B"));
    slow.until([&] { return slow.wire.reads > slow.consumedReads; });
    slow.advance(15000);
    slow.until([&] { return slow.app.history().entries().size() == 1; });
    check(slow.app.history().entries().front().originalUtf8 == "B" &&
              slow.gaps == std::vector{GapReason::Timeout},
          "final timeout");
}
void earlyTerminalReplay() {
    Fixture f;
    f.ready();
    f.feed(2400);
    f.append();
    f.message(f.item("A", "completed", "done"));
    auto error = f.item("A", "failed", {});
    error["error"] = Json{{"type", "authentication_error"}};
    f.message(error);
    f.cut();
    f.write("input_audio_buffer.commit");
    f.ack("A");
    f.until([&] { return !f.app.history().entries().empty(); });
    check(f.app.snapshot().phase == Phase::Running, "later item failure superseded early authority");
}
void rejectedCommand() {
    Fixture f;
    f.ready();
    f.feed(1);
    f.cut();
    f.append();
    auto commit = f.write("input_audio_buffer.commit");
    f.message({{"type", "error"},
               {"error", Json{{"type", "invalid_request_error"},
                              {"code", "input_audio_buffer_commit_empty"},
                              {"event_id", commit["event_id"]}}}});
    f.until([&] { return f.retry.has_value(); });
    check(f.gaps == std::vector{GapReason::RecognitionFailed} && f.wire.writes == 3,
          "short tail rejection classification");
}
void recovery() {
    for (unsigned status : {401u, 403u, 407u, 429u, 502u}) {
        Fixture f;
        f.wire.holdHeaders = true;
        f.headers();
        net::Event e{net::Stage::Headers};
        e.status = status;
        e.retryAfter = "180";
        f.wire.sink(1, e);
        f.millis = 7000;
        f.locked();
        f.releaseOthers();
        f.apply(f.app.dispatch(DesktopAvailable{true}));
        check(!f.app.snapshot().run && !f.wire.reads, "ingress before revoke");
        if (status == 429 || status == 502) {
            check(f.retry && f.retry->due == TimePoint{} + 180s, "cooldown measured from receive");
            auto token = *f.retry;
            f.millis = 179999;
            f.apply(f.app.dispatch(RetryDue{token.session, token.token}));
            check(!f.app.snapshot().run, "early retry");
            f.millis = 180000;
            f.apply(f.app.dispatch(RetryDue{token.session, token.token}));
            auto next = f.app.snapshot().run;
            f.apply(f.app.dispatch(RetryDue{token.session, token.token}));
            check(next && *next != f.run && next == f.app.snapshot().run && f.wire.starts == 1,
                  "one fresh generation");
        } else
            check(f.app.snapshot().wait == (status == 407 ? WaitReason::Proxy : WaitReason::Credentials) &&
                      !f.retry,
                  "repair retained");
    }
    {
        Fixture f;
        f.headers();
        net::Event e{net::Stage::Headers};
        e.status = 429;
        f.wire.sink(1, e);
        f.frame(R"({"error":{"code":"insufficient_quota"}})", net::Frame::Http);
        f.frame({}, net::Frame::Http);
        f.until([&] { return f.app.snapshot().wait == WaitReason::AccountQuota; });
        check(!f.retry, "quota blocked");
    }
    for (auto code : {"permission_denied", "invalid_api_key", "insufficient_quota", "model_not_found"}) {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.cut();
        f.append();
        f.write("input_audio_buffer.commit");
        f.wire.holdRead = true;
        f.ack("A");
        auto e = f.item("A", "failed", {});
        e["error"] = Json{{"code", code}};
        f.message(e);
        f.locked();
        f.releaseOthers();
        f.apply(f.app.dispatch(DesktopAvailable{true}));
        WaitReason reason = std::string(code) == "insufficient_quota" ? WaitReason::AccountQuota
                            : std::string(code) == "model_not_found"  ? WaitReason::Configuration
                                                                      : WaitReason::Credentials;
        check(!f.app.snapshot().run && f.app.snapshot().wait == reason && !f.retry,
              "WS repair lost across revoke");
    }
    {
        Fixture f;
        f.ready();
        f.committed("A");
        f.message(f.item("A", "completed", "A"));
        f.until([&] { return !f.app.history().entries().empty(); });
        auto e = f.item("A", "failed", {});
        e["error"] = Json{{"type", "authentication_error"}};
        f.message(e);
        f.until([&] { return f.wire.reads > f.consumedReads; });
        check(!f.retry && f.app.snapshot().phase == Phase::Running,
              "retired failure poisoned active generation");
    }
}
void expiredCredential() {
    for (auto stage : {0, 1, 2, 3}) {
        Fixture f;
        if (stage == 0) {
            f.headers();
            f.wire.stage(net::Stage::Headers, 400);
            f.frame(R"({"error":{"code":"api_key_expired"}})", net::Frame::Http);
            f.frame({}, net::Frame::Http);
        } else if (stage == 1) {
            f.headers();
            f.wire.stage(net::Stage::Upgraded, 101);
            f.frame(R"({"error":{"code":"expired_api_)", net::Frame::TextFragment);
            f.frame(R"(key"}})");
        } else {
            if (stage == 2)
                f.configure();
            else
                f.ready();
            f.message({{"type", "error"}, {"error", Json{{"code", "token_expired"}}}});
        }
        f.until([&] { return f.app.snapshot().wait == WaitReason::Credentials; });
        f.releaseOthers();
        f.advance(60000);
        f.apply(f.app.dispatch(ConditionChanged{WaitReason::Network}));
        check(!f.retry && !f.app.snapshot().run && f.wire.starts == 1 &&
                  f.app.snapshot().wait == WaitReason::Credentials,
              "expired credential must settle without automatic retry");
    }
    Fixture f;
    f.ready();
    f.message({{"type", "error"}, {"error", Json{{"code", "session_expired"}}}});
    f.until([&] { return f.retry.has_value(); });
    check(f.app.snapshot().wait == WaitReason::Network, "expired session must not be mistaken for an expired key");
}
void lifecycle() {
    std::vector<SessionInput> stops{Visibility{false}, DesktopAvailable{false}, ClearCredential{19},
                                    Exit{}};
    for (const auto &stop : stops) {
        for (bool draining : {false, true}) {
            Fixture f;
            f.ready();
            f.feed(2400);
            f.cut();
            f.append();
            f.write("input_audio_buffer.commit", false);
            if (draining) {
                f.freeze();
                f.end();
            }
            f.apply(f.app.dispatch(stop));
            f.wire.written(2);
            auto late = QJsonDocument(f.item("A", "completed", "late")).toJson();
            f.wire.data(late, net::Frame::Text);
            f.wire.stage(net::Stage::Failed);
            f.releaseOthers();
            check(f.wire.writes == 3 && f.app.history().entries().empty() && !f.retry &&
                      !f.app.snapshot().run,
                  "interrupted run emitted new work");
        }
    }
    {
        Fixture f;
        f.ready();
        f.freeze();
        f.end();
        f.until([&] { return !f.app.snapshot().run; });
        check(f.wire.writes == 1, "empty drain uploaded");
    }
    {
        Fixture f;
        f.ready();
        f.feed(1);
        f.freeze();
        f.cut();
        f.append();
        f.write("input_audio_buffer.commit");
        check(f.app.snapshot().phase == Phase::Draining, "premature drain");
        f.end();
        f.ack("A");
        f.message(f.item("A", "completed", "tail"));
        f.until([&] { return !f.app.snapshot().run; });
        check(f.app.history().entries().size() == 1, "tail result not ahead of drained");
    }
    {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.cut();
        f.append();
        f.write("input_audio_buffer.commit", false);
        f.freeze();
        f.end();
        f.wire.holdRead = true;
        f.ack("A");
        f.message(f.item("A", "completed", "stale"));
        f.locked();
        f.wire.written(2);
        f.releaseOthers();
        check(f.app.snapshot().phase == Phase::Paused && f.app.history().entries().empty() && !f.retry &&
                  f.wire.writes == 3,
              "old result after lock");
    }
    {
        Fixture f;
        f.wire.holdRead = true;
        f.headers();
        f.wire.stage(net::Stage::Upgraded, 101);
        f.message({{"type", "session.created"}});
        f.locked();
        f.releaseOthers();
        check(f.wire.writes == 0, "configuration sent after revoke");
    }
    {
        Fixture f;
        auto s = f.configure();
        f.wire.holdRead = true;
        f.message({{"type", "unknown"}});
        f.message({{"type", "session.updated"}, {"session", s}});
        f.locked();
        f.releaseOthers();
        check(f.app.snapshot().phase == Phase::Paused, "late ready");
    }
    {
        Fixture f;
        f.ready();
        f.feed(1);
        f.freeze();
        f.cut();
        f.append(false);
        f.advance(2000);
        f.until([&] { return !f.app.snapshot().run; });
        f.wire.written(1);
        check(f.wire.writes == 2, "expired drain committed");
    }
}
void linkReceiptReplay(bool delayedReady) {
    Fixture f;
    f.wire.stage(net::Stage::Failed);
    f.until([&]{return f.retry.has_value();});
    f.releaseOthers();
    f.worker.reset();
    auto timer=*f.retry;
    f.retry.reset();
    f.millis=1000;
    f.apply(f.app.dispatch(RetryDue{timer.session,timer.token}));
    f.run=*f.app.snapshot().run;
    f.apply(f.app.dispatch(EndpointReady{f.run,{2,48000,1,SampleEncoding::Float,32,32,0,4}}));
    f.apply(f.app.dispatch(ProcessorReady{f.run}));
    f.worker=std::make_unique<cloud::RealtimeTranscriber>(f.app.inbox(),f.wire,
        PrepareRoute{f.run,Route::CloudRealtime,f.settings.realtimeModel,"ja","fixture"},f.clock);
    f.until([&]{return f.wire.starts==2;});
    auto config=f.configure();
    f.until([&]{return f.wire.reads>f.consumedReads;});
    ++f.consumedReads;
    auto updated=QJsonDocument(Json{{"type","session.updated"},{"session",config}}).toJson();
    auto delayIngress=[&](auto deliver,int ms){
        f.sampled=false; f.releaseClock=false;
        std::jthread incoming([&]{holdSinkClock=true;deliver();});
        f.sampled.wait(false); // Native receipt timestamp sampled, protocol worker has not seen it.
        f.millis+=ms;
        f.releaseClock=true; f.releaseClock.notify_all();
    };
    delayIngress([&]{f.wire.data(updated,net::Frame::Text);},delayedReady?500:0);
    f.until([&]{return f.app.snapshot().phase==Phase::Starting;});
    f.apply(f.app.dispatch(Started{f.run}));
    f.millis=1000+(delayedReady?30100:29900);
    delayIngress([&]{f.wire.stage(net::Stage::Failed);},delayedReady?0:200);
    f.until([&]{return f.retry.has_value();});
    auto delay=f.retry->due-f.clock();
    check(delayedReady ? delay<=1s : delay>=1600ms,"physical receipt controls healthy backoff reset");
}
void timing() {
    linkReceiptReplay(false);
    linkReceiptReplay(true);
    {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.cut();
        f.append();
        f.write("input_audio_buffer.commit", false);
        f.wire.holdRead = true;
        f.message({{"type", "irrelevant"}});
        f.millis = 2900;
        f.ack("A");
        f.wire.written(2);
        f.advance(200);
        f.wire.resume();
        f.message(f.item("A", "completed", "received in time"));
        f.until([&] { return f.app.history().entries().size() == 1; });
        check(!f.retry, "on-time ACK and write receipt timed out behind executor work");
    }
    Fixture f;
    f.ready();
    f.wire.deferWrite = true;
    f.feed(2400);
    f.cut();
    f.until([&] { return f.wire.pendingWrite(); });
    f.advance(4000);
    f.wire.initiateWrite();
    f.append();
    f.until([&] { return f.wire.pendingWrite(); });
    f.advance(4000);
    f.wire.initiateWrite();
    f.write("input_audio_buffer.commit");
    f.ack("A");
    f.message(f.item("A", "completed", "timely"));
    f.until([&] { return !f.app.history().entries().empty(); });
    check(!f.retry, "timer started before driver initiation");
    Fixture early;
    early.ready();
    early.wire.deferWrite = true;
    early.feed(2400);
    early.cut();
    early.until([&] { return early.wire.pendingWrite(); });
    early.message(early.item("orphan", "delta", "orphan"));
    early.until([&] { return early.wire.reads > early.consumedReads; });
    early.wire.initiateWrite();
    early.append();
    early.until([&] { return early.wire.pendingWrite(); });
    early.wire.initiateWrite();
    early.write("input_audio_buffer.commit");
    early.ack("different");
    early.message(early.item("different", "completed", "right"));
    early.until([&] { return !early.app.history().entries().empty(); });
    check(early.app.history().entries().front().originalUtf8 == "right",
          "uninitiated audio became a preview candidate");
}
void residency() {
    Fixture f;
    f.ready();
    auto pcm = std::make_shared<std::vector<std::byte>>(96000);
    std::weak_ptr<const std::vector<std::byte>> backing = pcm;
    f.worker->enqueue(audio::Audio24{f.run, {1, 48000, 100, 96100}, 0, std::move(pcm), {100, 0}});
    f.append();
    f.append(false);
    check(backing.expired(), "credited bytes still retained in the full input allocation");
    f.samples = 48000;
    f.feed(2400); // replaces exactly the acknowledged prefix
    f.wire.written(2);
    f.append();
    check(!f.retry, "96 KB admitted PCM spuriously overflowed");
}
void bounds() {
    {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.append(false);
        f.feed(45600);
        f.feed(1);
        f.until([&] { return f.retry.has_value(); });
        check(f.wire.writes == 2, "writing PCM excluded");
    }
    {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.append(false);
        for (int i = 0; i <= 256; ++i)
            f.cut();
        f.until([&] { return f.retry.has_value(); });
    }
    {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.append(false);
        f.advance(3000);
        f.until([&] { return f.retry.has_value(); });
    }
    {
        Fixture f;
        f.ready();
        f.feed(1);
        f.samples = 9;
        f.feed(1);
        f.until([&] { return f.retry.has_value(); });
    }
    for (auto invalid : {QByteArray("{"), QByteArray("{\"type\":\"") + QByteArray(1, char(0xff)) + "\"}"}) {
        Fixture f;
        f.ready();
        f.frame(invalid);
        f.until([&] { return f.retry.has_value(); });
    }
    {
        Fixture f;
        f.ready();
        for (int i = 0; i < 16; ++i)
            f.frame(QByteArray(16384, ' '), net::Frame::TextFragment);
        f.frame("x");
        f.until([&] { return f.retry.has_value(); });
    }
    for (auto frame : {net::Frame::Binary, net::Frame::Close}) {
        Fixture f;
        f.ready();
        f.frame("x", frame);
        f.until([&] { return f.retry.has_value(); });
    }
    {
        Fixture f;
        f.ready();
        for (int i = 0; i < 9; ++i)
            f.committed(QString::number(i));
        f.until([&] { return !f.gaps.empty(); });
        check(f.gaps.front() == GapReason::CapacityExceeded, "8 pending finals");
        auto done = f.item("0", "completed", "late");
        f.message(done);
        f.message(f.item("1", "completed", "first"));
        f.until([&] { return f.app.history().entries().size() == 1; });
        check(f.app.history().entries()[0].origin.seq == 2, "evicted id reentered");
    }
    {
        Fixture f;
        f.ready();
        f.committed("A");
        for (int i = 0; i <= 4; ++i)
            f.frame("{}", net::Frame::Text);
        auto delta = f.item("A", "delta", "shown");
        f.message(delta);
        f.draft("shown");
        for (int i = 0; i < 5; ++i)
            f.message(f.item("A", "delta", QString(16384, 'a')));
        f.message(f.item("A", "completed", "authoritative"));
        f.until([&] { return f.app.history().entries().size() == 1; });
        f.committed("B");
        // Individual native reads are bounded even for a large final.
        auto body =
            QJsonDocument(f.item("B", "completed", QString(65537, 'x'))).toJson(QJsonDocument::Compact);
        for (qsizetype i = 0; i < body.size(); i += 16384)
            f.frame(body.mid(i, 16384),
                    i + 16384 < body.size() ? net::Frame::TextFragment : net::Frame::Text);
        f.until([&] { return !f.gaps.empty(); });
        check(f.gaps.back() == GapReason::TextLimit, "authority length");
    }
    {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.append();
        f.message(f.item("A", "delta", "A"));
        f.draft("A");
        f.advance(39000);
        f.feed(2400);
        f.append();
        f.advance(39000);
        f.cut();
        f.write("input_audio_buffer.commit");
        f.ack("A");
        f.message(f.item("A", "completed", "sparse"));
        f.until([&] { return f.app.history().entries().size() == 1; });
    }
    {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.append();
        f.message(f.item("A", "delta", "A"));
        f.draft("A");
        f.advance(40000);
        f.until([&] { return f.retry.has_value(); });
    }
    {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.cut();
        f.append();
        f.write("input_audio_buffer.commit");
        f.feed(2400);
        f.append();
        f.message(f.item("B", "delta", "ambiguous"));
        f.until([&] { return f.wire.reads > f.consumedReads; });
        check(!f.app.snapshot().captions.main, "guessed draft");
        f.ack("A");
        f.cut();
        f.write("input_audio_buffer.commit");
        f.ack("B");
        f.message(f.item("B", "completed", "B"));
        f.message(f.item("A", "completed", "A"));
        f.until([&] { return f.app.history().entries().size() == 2; });
    }
    {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.append();
        f.message(f.item("wrong", "delta", "wrong"));
        f.draft("wrong");
        f.cut();
        f.write("input_audio_buffer.commit");
        f.ack("A");
        f.until([&] { return f.retry.has_value(); });
    }
}
void nativeLifecycle() {
    using namespace myasr::test;
    Script script;
    script.response.status = 101;
    auto transport =
        net::detail::makeTransport([&](net::detail::Post) { return std::make_unique<FakeDriver>(script); });
    SessionController app{std::chrono::steady_clock::now, [] {}};
    SessionSettings settings;
    settings.route = Route::CloudRealtime;
    settings.cloudKey = "fixture";
    app.dispatch(SettingsLoaded{settings});
    app.dispatch(DesktopAvailable{true});
    auto run = *app.snapshot().run;
    app.dispatch(EndpointReady{run, {1, 48000, 1, SampleEncoding::Float, 32, 32, 0, 4}});
    app.dispatch(ProcessorReady{run});
    cloud::RealtimeTranscriber route(
        app.inbox(), *transport, {run, settings.route, settings.realtimeModel, "ja", settings.cloudKey});
    auto target = script.opened.get();
    check(target.upgrade && target.host == L"api.openai.com" &&
              target.path == L"/v1/realtime?intent=transcription",
          "native allowlisted endpoint");
    auto next = [&](Kind kind) {
        auto p = script.pending.get();
        check(p.op->kind == kind, "native operation");
        return p;
    };
    next(Kind::Send).finish({});
    next(Kind::Headers).finish({});
    auto reply = [&](Json j) {
        auto p = next(Kind::WsRead);
        auto b = QJsonDocument(j).toJson(QJsonDocument::Compact);
        std::copy(b.begin(), b.end(), p.op->incoming.begin());
        p.finish({0, unsigned(b.size()), net::Frame::Text});
    };
    reply({{"type", "session.created"}});
    auto update = next(Kind::WsWrite);
    auto &body = *update.op->outgoing;
    auto config =
        QJsonDocument::fromJson(QByteArray(reinterpret_cast<const char *>(body.data()), body.size()))
            .object()
            .value("session");
    update.finish({0, unsigned(body.size())});
    reply({{"type", "session.updated"}, {"session", config}});
    auto until = [&](auto predicate) {
        auto limit = std::chrono::steady_clock::now() + 3s;
        while (!predicate()) {
            app.consumeBatch();
            check(std::chrono::steady_clock::now() < limit, "native receipt timed out");
            std::this_thread::sleep_for(1ms);
        }
    };
    until([&] { return app.snapshot().phase == Phase::Starting; });
    app.dispatch(Started{run});
    auto reading = next(Kind::WsRead);
    route.enqueue(
        audio::Audio24{run, {1, 48000, 0, 4800}, 0, std::make_shared<std::vector<std::byte>>(4800), {}});
    auto writing = next(Kind::WsWrite);
    auto effects = app.dispatch(DesktopAvailable{false});
    for (auto &e : effects)
        if (auto c = std::get_if<CancelRun>(&e))
            route.cancel(c->run);
    auto closed = script.closed.get();
    for (auto owner : {Owner::Endpoint, Owner::Processor})
        app.dispatch(Released{run, owner});
    app.consumeBatch();
    check(app.snapshot().outstandingOwners == 1, "route Released before native handle closed");
    reading.finish({0, 0, net::Frame::Close});
    writing.finish({0, unsigned(writing.op->outgoing->size())});
    app.consumeBatch();
    check(app.snapshot().outstandingOwners == 1, "late operation forged release");
    closed();
    until([&] { return app.snapshot().outstandingOwners == 0; });
    check(app.snapshot().phase == Phase::Paused && app.history().entries().empty(),
          "retired native generation");
}
void relay() {
    struct QuietDetector : audio::VadDetector {
        std::vector<float> detect(std::span<const float> in) override {
            return std::vector<float>(in.size() / audio::vadWindow, 0);
        }
        void reset() override {}
    };
    for (bool vad : {true, false}) {
        Fixture f;
        f.ready();
        QByteArray input, observed;
        size_t staged{}, turns{};
        std::vector<uint64_t> cuts;
        auto readPacket = [&] {
            auto b = f.append();
            observed += b;
            staged -= size_t(b.size());
        };
        audio::Segmenter segmenter({f.run,
                                    {1, 48000, 1, SampleEncoding::Float, 32, 32, 0, 4},
                                    {vad, vad ? 300 : 6000},
                                    Route::CloudRealtime,
                                    "ja"},
                                   vad ? std::make_unique<QuietDetector>() : nullptr,
                                   {{},
                                    {},
                                    [&](audio::Audio24 a) {
                                        staged += a.pcm16le->size();
                                        f.worker->enqueue(std::move(a));
                                        while (staged >= 4800)
                                            readPacket();
                                    },
                                    [&](audio::Cut cut) {
                                        cuts.push_back(cut.end24);
                                        f.worker->enqueue(cut);
                                        if (staged)
                                            readPacket();
                                        f.write("input_audio_buffer.commit");
                                        auto id = QString::number(++turns);
                                        f.ack(id);
                                        f.message(f.item(id, "completed", "text"));
                                    }});
        for (uint64_t slice = 0; slice < 310; ++slice) {
            // The first thirty seconds use genuine silent PCM; the last second includes background.
            auto pcm = std::make_shared<std::vector<std::byte>>(
                4800, slice >= 300 && slice % 2 ? std::byte{13} : std::byte{});
            input.append(reinterpret_cast<const char *>(pcm->data()), pcm->size());
            SourceSpan range{1, 48000, slice * 4800, (slice + 1) * 4800};
            segmenter.push(audio::Audio24{f.run, range, slice * 2400, std::move(pcm), {}});
            if (vad)
                segmenter.push(audio::Block16{
                    f.run, range, slice * 1600, std::make_shared<std::vector<float>>(1600), {}});
        }
        segmenter.seal(audio::CutReason::Idle);
        segmenter.seal(audio::CutReason::Idle);
        f.until([&] { return f.app.history().entries().size() == 1; });
        check(input == observed && f.wire.writes == f.nextWrite, "continuous PCM across silence and idle");
        check(cuts.front() == uint64_t(vad ? 30 : 6) * 24000 && cuts.back() == 31 * 24000 &&
                  cuts.size() == (vad ? 2 : 6),
              "segmenter cut boundaries");
        check(f.app.history().entries().back().sourceSpan.beginFrame == 30 * 48000,
              "silent turns suppressed");
    }
}
void mapLimits() {
    Fixture f;
    f.ready();
    cloud::RealtimeTurnMap map(f.app.inbox());
    using J = nlohmann::json;
    auto now = f.clock();
    const std::optional<cloud::RealtimeTurn> none;
    for (uint64_t seq = 1; seq <= 4096; ++seq) {
        auto id = std::to_string(seq);
        std::optional<cloud::RealtimeTurn> pending =
            cloud::RealtimeTurn{{f.run, seq}, {1, 48000, seq - 1, seq}, true};
        check(f.app.inbox().publish(Open{pending->key, {1, 48000, seq - 1}, "ja"}), "bounded map open");
        map.markSent(seq);
        auto candidates = map.candidates();
        check(map.message({{"type", "input_audio_buffer.committed"}, {"item_id", id}}, none, pending,
                          candidates, true, now),
              "bounded map ACK");
        if (seq == 1) {
            J delta{{"type", "conversation.item.input_audio_transcription.delta"},
                    {"item_id", id},
                    {"content_index", 0},
                    {"delta", "x"}};
            for (int i = 0; i < 1025; ++i) {
                delta["event_id"] = std::to_string(i);
                map.message(delta, none, pending, {}, false, now);
            }
            f.apply(f.app.consumeBatch());
            check(f.app.snapshot().captions.main->text.size() == 1024, "ID budget freezes draft");
        }
        bool ongoing = map.message({{"type", "conversation.item.input_audio_transcription.completed"},
                                    {"item_id", id},
                                    {"content_index", 0},
                                    {"transcript", "ok"}},
                                   none, pending, {}, false, now);
        check(ongoing, "legal final at the retirement limit");
        f.apply(f.app.consumeBatch());
    }
    check(map.empty() && f.app.history().entries().back().origin.seq == 4096,
          "authoritative settlement at retirement bound");
}
void inputLoss() {
    for (int variant : {0, 1, 2, 3}) {
        Fixture f;
        f.ready();
        if (variant == 0)
            f.feed(48001);
        if (variant == 1) {
            f.samples = 30;
            f.feed(7);
        }
        if (variant == 2) {
            f.feed(2401);
            f.append(false);
            f.feed(45599);
            f.feed(1);
        }
        if (variant == 3) {
            f.committed("kept");
            f.message(f.item("kept", "completed", "kept"));
            f.until([&] { return !f.app.history().entries().empty(); });
            f.samples = 2399;
            f.feed(4);
        }
        f.until([&] { return f.retry.has_value(); });
        uint64_t begin = variant == 1   ? 160
                         : variant == 3 ? 4900
                                        : 100,
                 end = variant == 1   ? 174
                       : variant == 3 ? 4906
                                      : 96102;
        auto expected =
            variant == 1 || variant == 3 ? GapReason::InputDiscontinuity : GapReason::QueueDropped;
        for (auto &g : f.reports) {
            if (g.reason != expected)
                continue;
            auto s = g.sourceSpan;
            check(s && s->beginFrame == begin && s->sampleRate == 48000 && s->epoch == 1,
                  "missing/overlapping source extent");
            begin = s->endFrame;
        }
        check(begin == end, "unreported source loss");
    }
}
void writeFailureLoss() {
    Fixture f;
    f.ready();
    f.feed(2401);
    check(f.append(false).size() == 4800, "held 100 ms append");
    // The one-sample tail is contiguous with the append. The queued successor
    // starts after an idle interval, so that unobserved interval must stay empty.
    f.cut();
    f.worker->enqueue(audio::Audio24{f.run, {1, 48000, 5010, 5016}, 2401,
                                    std::make_shared<const std::vector<std::byte>>(6),
                                    {5010, 2401}});
    f.wire.stage(net::Stage::Failed);
    f.until([&] { return f.retry.has_value(); });
    check(f.reports.size() == 3, "write failure omitted unassigned PCM");
    auto span = [&](size_t i, GapReason reason, uint64_t begin, uint64_t end) {
        const auto &g = f.reports.at(i);
        return g.run == f.run && g.reason == reason && g.sourceSpan && g.sourceSpan->epoch == 1 &&
               g.sourceSpan->sampleRate == 48000 && g.sourceSpan->beginFrame == begin &&
               g.sourceSpan->endFrame == end;
    };
    check(span(0, GapReason::ResultUnknown, 100, 4900) && span(1, GapReason::QueueDropped, 4900, 4902) &&
              span(2, GapReason::QueueDropped, 5010, 5016),
          "write failure misattributed sent or unsent source");
    f.releaseOthers();
    check(f.wire.closes == 1, "failed transfer release");
}

void acceptedAtRotation(bool drain) {
    Fixture f;
    f.fast = true;
    f.ready();
    for (int i = 1; i <= 4095; ++i) {
        const auto id = QString::number(i);
        f.feed(1);
        f.cut();
        f.append();
        f.write("input_audio_buffer.commit");
        f.ack(id);
        f.message(f.item(id, "completed", "ok"));
    }
    f.feed(2400);
    check(f.append(false).size() == 4800, "last append before rotation");
    f.cut();
    f.feed(3);
    f.cut();
    if (drain) {
        f.freeze();
        f.end();
    }
    f.wire.written(f.nextWrite - 1);
    f.write("input_audio_buffer.commit");
    f.ack("last");
    f.message(f.item("last", "completed", "last"));
    f.until([&] { return f.app.snapshot().run != f.run; });
    check(f.reports.size() == 1, "rotation discarded accepted successor silently");
    const auto &g = f.reports.front();
    check(g.run == f.run && g.reason == GapReason::QueueDropped && g.sourceSpan &&
              g.sourceSpan->epoch == 1 && g.sourceSpan->sampleRate == 48000 &&
              g.sourceSpan->beginFrame == 13090 && g.sourceSpan->endFrame == 13096,
          "rotation lost successor coordinates");
    check(f.wire.writes == 8193 && !f.wire.pendingWrite() && f.retry.has_value() == !drain &&
              f.app.history().entries().back().origin.seq == 4096 &&
              f.app.history().entries().back().originalUtf8 == "last",
          "last committed result or controller handoff lost");
    f.until([&] { return f.app.snapshot().outstandingOwners == 2; });
    check(f.wire.closes == 1, "rotated transfer release");
}

void ingressOrder() {
    Fixture f;
    f.ready();
    f.feed(2400);
    f.cut();
    f.append();
    f.write("input_audio_buffer.commit");
    f.until([&] { return f.wire.reads > f.consumedReads; });
    ++f.consumedReads;
    QByteArray ack = R"({"type":"input_audio_buffer.committed","item_id":"A"})";
    ack = ack.leftJustified(16 * 1024, ' ');
    for (int i = 0; i < 15; ++i) {
        f.wire.data(i == 0 ? ack : QByteArray(16384, ' '), net::Frame::TextFragment);
        f.until([&] { return f.wire.reads > f.consumedReads; });
        ++f.consumedReads;
    }
    f.millis = 2999;
    std::thread arriving([&] {
        holdSinkClock = true;
        f.wire.data(QByteArray(16384, ' '), net::Frame::Text);
    });
    f.sampled.wait(false);
    f.millis = 3000;
    f.worker->clockChanged();
    f.advanced.wait(false);
    f.worker->clockChanged();
    f.releaseClock = true;
    f.releaseClock.notify_all();
    arriving.join();
    f.message(f.item("A", "completed", "on time"));
    f.until([&] { return !f.app.history().entries().empty(); });
}
Json auth(Fixture &f, QString id) {
    auto e = f.item(id, "failed", {});
    e["error"] = Json{{"code", "invalid_api_key"}};
    return e;
}
void lateFault() {
    for (bool awaitingAck : {true, false}) {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.append();
        f.message(f.item("A", "delta", "a"));
        f.draft("a");
        if (awaitingAck) {
            f.cut();
            f.write("input_audio_buffer.commit");
        }
        f.until([&] { return f.wire.reads > f.consumedReads; });
        f.wire.holdRead = true;
        f.message({{"type", "noop"}});
        f.until([&] { return f.wire.reads > f.consumedReads; });
        f.millis = awaitingAck ? 3001 : 40001;
        f.message(auth(f, "A"));
        f.wire.resume();
        f.until([&] { return f.retry.has_value() || f.app.snapshot().wait == WaitReason::Credentials; });
        check(f.retry && f.app.snapshot().wait == WaitReason::Network,
              "expired early item overrode protocol timeout");
    }
    {
        Fixture f;
        f.ready();
        f.feed(2400);
        f.append();
        f.message(f.item("A", "delta", "one", "same-event"));
        f.draft("one");
        auto replay = auth(f, "A");
        replay["event_id"] = "same-event";
        f.message(replay);
        f.cut();
        f.write("input_audio_buffer.commit");
        f.ack("A");
        f.message(replay);
        f.message(f.item("A", "completed", "valid"));
        f.until([&] { return !f.app.history().entries().empty(); });
        f.message(replay);
        f.until([&] { return f.wire.reads > f.consumedReads; });
        check(f.app.snapshot().phase == Phase::Running, "duplicate item error blocked the route");
    }
    for (int ms : {15001, 14999}) {
        Fixture f;
        f.ready();
        f.committed("A");
        f.until([&] { return f.wire.reads > f.consumedReads; });
        f.wire.holdRead = true;
        f.message({{"type", "noop"}});
        f.until([&] { return f.wire.reads > f.consumedReads; });
        f.millis = ms;
        f.message(auth(f, "A"));
        f.wire.resume();
        if (ms == 15001) {
            f.until([&] { return !f.gaps.empty(); });
            f.apply(f.app.consumeBatch());
            f.committed("B");
            f.message(f.item("B", "completed", "still running"));
            f.until([&] { return !f.app.history().entries().empty(); });
            check(f.gaps.front() == GapReason::Timeout && f.app.snapshot().phase == Phase::Running,
                  "expired failure stopped route");
        } else
            f.until([&] { return f.app.snapshot().wait == WaitReason::Credentials; });
    }
}
void stopNativeWrites() {
    Fixture f;
    f.ready();
    f.committed("A");
    f.wire.deferWrite = true;
    f.feed(2400);
    f.until([&] { return f.wire.pendingWrite(); });
    f.wire.holdRead = true;
    f.message({{"type", "noop"}});
    f.message(auth(f, "A"));
    auto before = f.wire.writes.load();
    f.wire.initiateWrite();
    check(before == f.wire.writes, "native audio started after definitive failure");
    f.wire.resume();
    f.until([&] { return f.app.snapshot().wait == WaitReason::Credentials; });
}
void ingressCertificate() {
    for (auto id : {1u, 2u}) {
        Fixture f;
        f.wire.holdHeaders = true;
        f.headers();
        net::Event e{net::Stage::Failed};
        e.error = 12175;
        f.wire.sink(id, e);
        f.locked();
        f.releaseOthers();
        f.apply(f.app.dispatch(DesktopAvailable{true}));
        if (id == 1)
            check(!f.app.snapshot().run && f.app.snapshot().wait == WaitReason::Certificate && !f.retry,
                  "certificate lost across lock");
        else
            check(f.app.snapshot().run && f.app.snapshot().run != f.run,
                  "foreign transfer poisoned recovery");
    }
}
void rotation() {
    Fixture f;
    f.fast = true;
    f.ready();
    for (int i = 1; i <= 4096; ++i) {
        QString id = QString::number(i);
        f.feed(1);
        f.cut();
        f.append();
        f.write("input_audio_buffer.commit");
        f.ack(id);
        if (i == 4096) {
            f.feed(2400);
            f.cut();
            // Use an unrelated read to let the route process the queued new turn.
            f.message({{"type", "noop"}});
            f.until([&] { return f.wire.reads > f.consumedReads; });
        }
        f.message(f.item(id, "completed", "ok"));
    }
    f.until([&] { return f.retry.has_value(); });
    check(f.wire.writes == 8193 && !f.wire.pendingWrite() &&
              f.app.history().entries().back().origin.seq == 4096 &&
              std::ranges::find(f.gaps, GapReason::ProtocolViolation) == f.gaps.end(),
          "active audio crossed retirement boundary");
}
int main(int argc, char **argv) {
    try {
        std::string scenario = argc > 1 ? argv[1] : "handshake";
        if (scenario == "loss")
            inputLoss();
        else if (scenario == "write_loss")
            writeFailureLoss();
        else if (scenario == "rotation_backlog" || scenario == "rotation_drain")
            acceptedAtRotation(scenario == "rotation_drain");
        else if (scenario == "ingress_order")
            ingressOrder();
        else if (scenario == "late_fault")
            lateFault();
        else if (scenario == "stop_native")
            stopNativeWrites();
        else if (scenario == "certificate")
            ingressCertificate();
        else if (scenario == "rotation")
            rotation();
        else if (scenario == "handshake")
            handshake();
        else if (scenario == "send")
            sending();
        else if (scenario == "results")
            results();
        else if (scenario == "timing")
            timing();
        else if (scenario == "native")
            nativeLifecycle();
        else if (scenario == "bounds") {
            residency();
            bounds();
            mapLimits();
        } else if (scenario == "relay")
            relay();
        else if (scenario == "lifecycle")
            lifecycle();
        else if (scenario == "expired_credential")
            expiredCredential();
        else if (scenario == "recovery") {
            earlyTerminalReplay();
            rejectedCommand();
            recovery();
        } else
            throw std::runtime_error("scenario missing");
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
