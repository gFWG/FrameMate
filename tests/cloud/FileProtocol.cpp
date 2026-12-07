#include "cloud/FileTranscriber.h"
#include "core/SessionController.h"
#include "desktop/DesktopViewModel.h"
#include "resources/SettingsCodec.h"
#include <QByteArray>
#include <QtEndian>
#include <iostream>
#include <thread>
#include <windows.h>
#include <winhttp.h>
using namespace myasr;
using namespace myasr::core;
using namespace std::chrono_literals;
void check(bool condition, const char *label) {
    if (!condition)
        throw std::runtime_error(label);
}
struct Wire : net::Transport {
    std::mutex mutex;
    net::Sink sink;
    net::FileRequest request;
    QByteArray sent;
    std::atomic_uint starts{}, writes{}, reads{}, headersCount{}, closes{};
    std::atomic_bool holdHeaders{}, holdRead{};
    net::Transfer start(net::Request r, net::Sink s) override {
        std::lock_guard lock(mutex);
        request = std::get<net::FileRequest>(std::move(r));
        sink = std::move(s);
        sent.clear();
        reads = 0;
        headersCount = 0;
        closes = 0;
        writes = 0;
        return ++starts;
    }
    void write(net::Transfer, net::Buffer b, net::Lane) override {
        std::lock_guard lock(mutex);
        sent.append(reinterpret_cast<const char *>(b->data()), b->size());
        ++writes;
    }
    void headers(net::Transfer) override {
        ++headersCount;
        holdHeaders.wait(true);
    }
    void resumeHeaders() {
        holdHeaders = false;
        holdHeaders.notify_all();
    }
    void read(net::Transfer) override {
        ++reads;
        holdRead.wait(true);
    }
    void resumeRead() {
        holdRead = false;
        holdRead.notify_all();
    }
    void cancel(net::Transfer) override { ++closes; }
    void event(net::Stage stage, QByteArray data = {}, unsigned status = 0, std::string retry = {}) {
        net::Event e{stage};
        e.data.assign(data.begin(), data.end());
        e.status = status;
        e.retryAfter = retry;
        std::lock_guard lock(mutex);
        sink(starts, std::move(e));
    }
};
struct Fixture {
    std::atomic_int ticks{};
    Clock clock = [this] { return TimePoint{} + std::chrono::milliseconds(ticks.load()); };
    SessionController app{clock, [] {}};
    Wire wire;
    SessionSettings settings;
    RunKey run;
    std::unique_ptr<cloud::FileTranscriber> worker;
    std::vector<GapReason> gaps;
    std::optional<ScheduleRetry> retry;
    uint64_t next{}, position{};
    Fixture() {
        settings.route = Route::CloudFile;
        settings.cloudKey = "test-token";
        app.dispatch(SettingsLoaded{settings});
        app.dispatch(DesktopAvailable{true});
        run = *app.snapshot().run;
        worker = std::make_unique<cloud::FileTranscriber>(
            app.inbox(), wire, PrepareRoute{run, settings.route, settings.fileModel, "ja", settings.cloudKey},
            clock, [] { return std::chrono::system_clock::time_point{}; });
        app.dispatch(EndpointReady{run, {1, 16000, 1, SampleEncoding::Float, 32, 32, 0, 4}});
        app.dispatch(ProcessorReady{run});
        until([&] { return app.snapshot().phase == Phase::Starting; });
        app.dispatch(Started{run});
    }
    ~Fixture() {
        worker->cancel(run);
        wire.resumeHeaders();
        wire.resumeRead();
        if (wire.starts)
            wire.event(net::Stage::Released);
    }
    void apply(Effects effects) {
        for (auto &e : effects) {
            if (auto c = std::get_if<CancelRun>(&e))
                worker->cancel(c->run);
            if (auto g = std::get_if<ReportGap>(&e))
                gaps.push_back(g->reason);
            if (auto r = std::get_if<ScheduleRetry>(&e))
                retry = *r;
        }
    }
    template <class F> void until(F predicate) {
        auto limit = std::chrono::steady_clock::now() + 4s;
        while (!predicate()) {
            apply(app.consumeBatch());
            check(std::chrono::steady_clock::now() < limit, "timed out");
            std::this_thread::sleep_for(1ms);
        }
    }
    void feed(size_t n) {
        auto samples = std::make_shared<std::vector<float>>(n);
        if (n >= 3) {
            (*samples)[0] = -2;
            (*samples)[1] = .5f;
            (*samples)[2] = 2;
        }
        TurnKey turn{run, ++next};
        auto from = position;
        position += std::max<size_t>(1, n);
        check(app.inbox().publish(Open{turn, {1, 16000, from}, "ja"}), "open");
        worker->enqueue({turn, {1, 16000, from, position}, 0, n, samples});
    }
    void upload() {
        until([&] { return wire.starts > 0; });
        wire.event(net::Stage::Sent);
        size_t offset = 0;
        while (offset < wire.request.bodyBytes) {
            until([&] {
                std::lock_guard lock(wire.mutex);
                return size_t(wire.sent.size()) > offset;
            });
            std::lock_guard lock(wire.mutex);
            net::Event e{net::Stage::Written};
            e.count = unsigned(wire.sent.size() - offset);
            offset = wire.sent.size();
            wire.sink(wire.starts, std::move(e));
        }
        until([&] { return wire.headersCount > 0; });
    }
    void response(QByteArray body, unsigned status = 200, std::string retryAfter = {}) {
        wire.event(net::Stage::Headers, {}, status, retryAfter);
        until([&] { return wire.reads > 0 || wire.closes; });
        if (wire.closes)
            return;
        for (qsizetype i = 0; i < body.size(); i += 16384) {
            auto before = wire.reads.load();
            wire.event(net::Stage::Data, body.mid(i, 16384));
            until([&] { return wire.reads > before || wire.closes; });
            if (wire.closes)
                return;
        }
        wire.event(net::Stage::Data);
    }
};
void validateWire(size_t n) {
    Fixture f;
    f.feed(n);
    f.upload();
    const auto &body = f.wire.sent;
    const auto mark = "--" + QByteArray::fromStdString(f.wire.request.boundary);
    check(body.size() == f.wire.request.bodyBytes && body.startsWith(mark + "\r\n") &&
              body.endsWith(mark + "--\r\n"),
          "multipart framing");
    check(body.count(mark) == 5, "four parts");
    for (const auto &pair :
         {std::pair{"model", "gpt-transcribe"}, {"response_format", "json"}, {"languages[]", "ja"}})
        check(body.contains(mark + "\r\nContent-Disposition: form-data; name=\"" + pair.first + "\"\r\n\r\n" +
                            pair.second + "\r\n"),
              "text field");
    auto file = mark + "\r\nContent-Disposition: form-data; name=\"file\"; "
                       "filename=\"segment.wav\"\r\nContent-Type: audio/wav\r\n\r\n";
    auto start = body.indexOf(file);
    check(start >= 0, "file part");
    start += file.size();
    auto wave = body.mid(start, body.indexOf("\r\n" + mark, start) - start);
    auto word = [&](int i) { return qFromLittleEndian<quint16>(wave.constData() + i); };
    auto dword = [&](int i) { return qFromLittleEndian<quint32>(wave.constData() + i); };
    check(wave.size() == 44 + 2 * n && wave.startsWith("RIFF") && dword(4) == wave.size() - 8 &&
              wave.mid(8, 8) == "WAVEfmt " && dword(16) == 16 && word(20) == 1 && word(22) == 1 &&
              dword(24) == 16000 && dword(28) == 32000 && word(32) == 2 && word(34) == 16 &&
              wave.mid(36, 4) == "data" && dword(40) == 2 * n,
          "WAV format");
    check(word(44) == 0x8000 && word(46) == 0x4000 && word(48) == 0x7fff, "PCM quantization");
    f.response(R"({"languages":[],"text":" はい "})");
    f.until([&] { return f.app.history().entries().size() == 1; });
    check(f.app.history().entries().front().originalUtf8 == " はい ", "raw text");
}
void capabilities() {
    auto disk = resources::codec::defaults();
    resources::codec::assign(disk, "recognition.route", "cloudFile");
    resources::codec::assign(disk, "recognition.language", "unlisted");
    auto problem = resources::codec::cloudIssue(disk);
    check(problem.contains("gpt-transcribe") && problem.contains("recognition.language"),
          "actionable invalid selection");
    auto options = resources::codec::options();
    for (auto &spec : cloud::models()) {
        auto id = QString::fromUtf8(spec.id);
        auto key = spec.route == Route::CloudFile ? "recognition.fileModelId" : "recognition.realtimeModelId";
        check(options[key].toStringList().contains(id), "model form");
        check(cloud::findModel(spec.route, spec.id) == &spec, "lookup");
        auto form = options["cloudLanguages"].toMap()[id].toStringList();
        check(form.size() == spec.languages.size() && !spec.supports("??"), "language choices");
        for (auto code : spec.languages)
            check(form.contains(QString::fromUtf8(code)), "language form");
        if (spec.isDefault)
            check(cloud::defaultModel(spec.route) == spec.id, "default");
    }
    check(cloud::models().size() == 3 && !cloud::findModel(Route::CloudFile, "gpt-live-transcribe") &&
              cloud::findModel(Route::CloudRealtime, "gpt-live-transcribe")->field ==
                  cloud::LanguageField::RealtimeLanguages &&
              cloud::findModel(Route::CloudRealtime, "gpt-realtime-whisper")->field ==
                  cloud::LanguageField::RealtimeLanguage,
          "model encodings");
    for (auto &[model, language, key, reason] :
         {std::tuple{"wrong", "ja", "token", WaitReason::Configuration},
          {"gpt-transcribe", "wrong", "token", WaitReason::Configuration},
          {"gpt-transcribe", "ja", "bad\rkey", WaitReason::Credentials}}) {
        SessionController app{std::chrono::steady_clock::now, [] {}};
        SessionSettings settings;
        settings.route = Route::CloudFile;
        settings.cloudKey = "token";
        app.dispatch(SettingsLoaded{settings});
        app.dispatch(DesktopAvailable{true});
        auto run = *app.snapshot().run;
        Wire wire;
        {
            cloud::FileTranscriber file(app.inbox(), wire, {run, Route::CloudFile, model, language, key});
        }
        app.consumeBatch();
        check(app.snapshot().wait == reason && wire.starts == 0, "local-only prepare");
    }
}
void invalid() {
    for (auto data :
         {QByteArray("{}"), QByteArray("{\"text\":1}"), QByteArray("{\"text\":\"\\ud800\"}"),
          QByteArray("{\"text\":\"\\x20\"}"), QByteArray("{\"text\":\"\xff\"}"),
          QByteArray("{\"text\":\"a\""), QByteArray("{\"text\":\"ok\"}") + QByteArray(1, 0) + "garbage",
          QByteArray("{\"text\":\"") + QByteArray(65537, 'a') + "\"}", QByteArray(262145, ' ')}) {
        Fixture f;
        f.feed(1);
        f.upload();
        f.response(data);
        f.until([&] { return !f.gaps.empty(); });
        check(f.app.history().entries().empty() && f.wire.starts == 1,
              "invalid response accepted or retried");
    }
    Fixture f;
    f.feed(0);
    f.feed(480001);
    f.until([&] { return f.gaps.size() == 2; });
    check(f.wire.starts == 0, "invalid segment sent");
    auto message = desktop::sessionStatus(f.app.snapshot());
    check(message.contains("960046") && message.contains(QStringLiteral("缩短")),
          "missing actual WAV size/shorten guidance");
}
void limits() {
    Fixture f;
    f.feed(1);
    f.until([&] { return f.wire.starts == 1; });
    for (int i = 0; i < 33; ++i)
        f.feed(1);
    f.until([&] { return f.gaps.size() == 1; });
    f.feed(480000);
    f.until([&] { return f.gaps.size() == 33; });
    f.ticks = 4999;
    f.worker->clockChanged();
    check(f.wire.starts == 1, "parallel request");
    f.ticks = 5000;
    f.worker->clockChanged();
    f.until([&] { return f.gaps.size() == 34; });
    check(std::ranges::all_of(f.gaps, [](auto g) { return g == GapReason::QueueDropped; }),
          "queue settlement");
    f.ticks = 30000;
    f.worker->clockChanged();
    f.until([&] { return f.retry.has_value(); });
    check(f.gaps.back() == GapReason::Timeout && f.wire.starts == 1, "send deadline");
}
void backoff() {
    TimePoint now{};
    SessionController app{[&] { return now; }, [] {}};
    SessionSettings settings;
    settings.route = Route::CloudFile;
    settings.cloudKey = "test";
    app.dispatch(SettingsLoaded{settings});
    app.dispatch(DesktopAvailable{true});
    for (int attempt = 0; attempt <= 3; ++attempt) {
        auto run = *app.snapshot().run;
        app.dispatch(EndpointReady{run, {1, 16000, 1, SampleEncoding::Float, 32, 32, 0, 4}});
        app.dispatch(ProcessorReady{run});
        app.dispatch(RouteReady{run});
        app.dispatch(Started{run});
        if (attempt == 3) {
            check(app.inbox().publish(Open{{run, 1}, {1, 16000, 0}, "ja"}), "open on last retry");
            check(app.inbox().publish(Final{{run, 1}, {1, 16000, 0, 1}, "ok"}), "final on last retry");
            app.consumeBatch();
        }
        auto effects = app.dispatch(Failed{run, WaitReason::Network});
        auto timer = std::get<ScheduleRetry>(effects.back());
        auto wait = timer.due - now;
        int ceiling = attempt == 3 ? 1 : std::min(30, 1 << attempt);
        check(wait <= std::chrono::seconds(ceiling) &&
                  wait >= std::chrono::milliseconds(ceiling * 800),
              "retry budget");
        for (auto owner : {Owner::Route, Owner::Endpoint, Owner::Processor})
            app.dispatch(Released{run, owner});
        now = timer.due;
        app.dispatch(RetryDue{timer.session, timer.token});
        check(app.snapshot().run && app.snapshot().run != run, "probe generation");
    }
}
void repairAcrossWake() {
    enum class Delivery { Settled, Pending, EndpointFailed };
    for (auto delivery : {Delivery::Settled, Delivery::Pending, Delivery::EndpointFailed}) {
        Fixture f;
        f.feed(1);
        f.upload();
        f.wire.event(net::Stage::Headers, {}, 403);
        // Wait for definitive cancellation without consuming the GUI inbox.
        const auto timeout = std::chrono::steady_clock::now() + 3s;
        while (!f.wire.closes && std::chrono::steady_clock::now() < timeout)
            std::this_thread::sleep_for(1ms);
        check(f.wire.closes, "403 did not settle at headers");
        if (delivery == Delivery::Settled)
            f.until([&] { return f.app.snapshot().phase == Phase::Waiting; });
        else if (delivery == Delivery::EndpointFailed) {
            f.apply(f.app.dispatch(Failed{f.run, WaitReason::Endpoint}));
            check(f.app.snapshot().wait == WaitReason::Credentials && !f.retry,
                  "endpoint failure replaced observed repair");
        }
        f.apply(f.app.dispatch(core::Sleep{}));
        f.apply(f.app.dispatch(Resume{}));
        f.wire.event(net::Stage::Released);
        for (auto owner : {Owner::Endpoint, Owner::Processor})
            f.app.dispatch(Released{f.run, owner});
        f.until([&] { return f.app.snapshot().outstandingOwners == 0; });
        f.apply(f.app.dispatch(SettingsCommitted{1, 1, f.settings}));
        f.apply(f.app.dispatch(DesktopAvailable{true}));
        f.apply(f.app.dispatch(Visibility{true})); // duplicate intent
        check(!f.app.snapshot().run && f.app.snapshot().wait == WaitReason::Credentials && !f.retry,
              "automatic wake cleared manual repair");
        f.apply(f.app.dispatch(SettingsCommitted{2, 2, f.settings}));
        check(!f.app.snapshot().run && canRetryRecognition(f.app.snapshot()),
              "unchanged save cannot retry repair");
        if (delivery == Delivery::Pending) {
            f.apply(f.app.dispatch(Visibility{false}));
            f.apply(f.app.dispatch(Visibility{true}));
        } else {
            f.apply(f.app.dispatch(RetryRecognition{}));
        }
        check(f.app.snapshot().run && f.app.snapshot().run != f.run && f.wire.starts == 1,
              "explicit repair did not prepare once");
    }
}
void headerIngress(unsigned status) {
    Fixture f;
    f.wire.holdHeaders = true;
    f.feed(1);
    f.upload();
    f.feed(2);
    // The serial owner is still inside headers(). event() returns after the transport sink returns.
    f.wire.event(net::Stage::Headers, {}, status, "180");
    check(!f.wire.reads && !f.wire.closes, "owner crossed the header barrier");
    f.apply(f.app.dispatch(DesktopAvailable{false}));
    f.wire.resumeHeaders();
    f.until([&] { return f.wire.closes.load() > 0; });
    check(!f.wire.reads && f.app.snapshot().outstandingOwners == 3,
          "late response changed cancellation or release");
    f.wire.event(net::Stage::Data, R"({"text":"late"})");
    f.wire.event(net::Stage::Released);
    for (auto owner : {Owner::Endpoint, Owner::Processor})
        f.app.dispatch(Released{f.run, owner});
    f.until([&] { return f.app.snapshot().outstandingOwners == 0; });
    f.apply(f.app.dispatch(DesktopAvailable{true}));
    if (status == 403) {
        check(!f.app.snapshot().run && f.app.snapshot().wait == WaitReason::Credentials && !f.retry,
              "403 queued before desktop lock lost repair");
    } else {
        check(!f.app.snapshot().run && f.retry && f.retry->due == TimePoint{} + 180s,
              "502 queued before desktop lock lost Retry-After");
        f.ticks = 179999;
        f.apply(f.app.dispatch(RetryDue{f.retry->session, f.retry->token}));
        check(!f.app.snapshot().run, "early prepare");
        f.ticks = 180000;
        f.apply(f.app.dispatch(RetryDue{f.retry->session, f.retry->token}));
        check(f.app.snapshot().run && f.app.snapshot().run != f.run, "new generation missing at deadline");
    }
    check(f.app.history().entries().empty() && f.wire.starts == 1, "old result or replay");
}

enum class ResponseEnd { Eof, Incomplete, Oversized };
void failureIngress(WaitReason reason, ResponseEnd end = ResponseEnd::Eof) {
    Fixture f;
    const bool tls = reason == WaitReason::Certificate;
    f.wire.holdHeaders = tls;
    f.feed(1);
    f.upload();
    f.feed(2);
    net::Event secure{net::Stage::Failed, ERROR_WINHTTP_SECURE_FAILURE};
    if (tls) {
        f.wire.sink(f.wire.starts, secure);
    } else {
        f.wire.event(net::Stage::Headers, {}, 429, "180");
        f.until([&] { return f.wire.reads == 1; });
        f.wire.event(net::Stage::Data, R"({"error":{"code":")");
        f.until([&] { return f.wire.reads == 2; });
        f.wire.holdRead = true;
        f.wire.event(net::Stage::Data, reason == WaitReason::AccountQuota || end != ResponseEnd::Eof
            ? R"(insufficient_quota"}})" : R"(rate_limit_exceeded"}})");
        f.until([&] { return f.wire.reads == 3; });
        f.wire.sink(f.wire.starts + 1, {net::Stage::Data}); // Foreign EOF cannot finish this body.
        if (end == ResponseEnd::Eof)
            f.wire.event(net::Stage::Data);
        if (end == ResponseEnd::Oversized)
            f.wire.event(net::Stage::Data, QByteArray(256 * 1024, ' '));
        if (end != ResponseEnd::Incomplete)
            f.wire.sink(f.wire.starts, secure); // A terminal receipt cannot be replaced.
    }
    check(!f.wire.closes, "owner passed command barrier");
    f.apply(f.app.dispatch(DesktopAvailable{false}));
    f.wire.resumeHeaders();
    f.wire.resumeRead();
    f.until([&] { return f.wire.closes > 0; });
    f.wire.event(net::Stage::Released);
    for (auto owner : {Owner::Endpoint, Owner::Processor})
        f.app.dispatch(Released{f.run, owner});
    f.until([&] { return !f.app.snapshot().outstandingOwners; });
    f.apply(f.app.dispatch(DesktopAvailable{true}));
    check(!f.app.snapshot().run && f.app.snapshot().wait == reason,
          "matching final HTTP receipt lost before automatic unlock");
    if (reason != WaitReason::Network) {
        check(!f.retry, "definitive failure retried automatically");
        f.apply(f.app.dispatch(RetryRecognition{}));
    }
    if (!tls) {
        check(!f.app.snapshot().run && f.retry && f.retry->due == TimePoint{} + 180s,
              "429 Retry-After was not preserved");
        f.ticks = 180000;
        f.apply(f.app.dispatch(RetryDue{f.retry->session, f.retry->token}));
    }
    check(f.app.snapshot().run && f.app.snapshot().run != f.run &&
              f.wire.starts == 1 && f.app.history().entries().empty(), "unexpected replay or retry");
}
void staleHeaderIngress() {
    Fixture f;
    f.feed(1);
    f.upload();
    auto old = f.wire.sink;
    f.response(R"({"text":"ok"})");
    f.until([&] { return f.wire.closes && f.app.history().entries().size() == 1; });
    f.wire.event(net::Stage::Released);
    f.wire.holdHeaders = true;
    f.feed(2);
    f.until([&] { return f.wire.starts == 2; });
    f.upload();
    net::Event stale{net::Stage::Headers};
    stale.status = 403;
    net::Event secure{net::Stage::Failed, ERROR_WINHTTP_SECURE_FAILURE};
    old(2, secure);
    f.wire.sink(1, secure);
    old(2, stale);         // stale sink, newer transfer ID
    f.wire.sink(1, stale); // current sink, stale ID
    f.wire.event(net::Stage::Headers, {}, 200);
    f.wire.event(net::Stage::Headers, {}, 502, "180"); // duplicate after the one valid response
    f.apply(f.app.dispatch(DesktopAvailable{false}));
    f.wire.resumeHeaders();
    f.until([&] { return f.wire.closes.load()>0; });
    f.wire.event(net::Stage::Released);
    for (auto owner : {Owner::Endpoint, Owner::Processor})
        f.app.dispatch(Released{f.run, owner});
    f.until([&] { return f.app.snapshot().outstandingOwners == 0; });
    f.apply(f.app.dispatch(DesktopAvailable{true}));
    check(f.app.snapshot().run && f.app.snapshot().run != f.run && !f.retry &&
              f.app.history().entries().size() == 1 && f.wire.starts == 2,
          "stale or duplicate header affected recovery");
}
void delayedHeaderDispatch() {
    Fixture f;
    f.wire.holdHeaders = true;
    f.feed(1);
    f.upload();
    f.wire.event(net::Stage::Headers, {}, 502, "180");
    f.ticks = 10000;
    f.wire.resumeHeaders();
    f.until([&] { return f.wire.reads.load()>0; });
    f.wire.event(net::Stage::Failed);
    f.until([&] { return f.retry.has_value(); });
    check(f.retry->due == TimePoint{} + 180s, "owner delay extended ingress deadline");
}
void interruptedRepair() {
    for (unsigned status : {401u, 403u, 407u}) {
        for (auto stop : {net::Stage::Failed, net::Stage::Released, net::Stage::Data}) {
            Fixture f;
            f.feed(1);
            f.upload();
            f.feed(2);
            f.wire.event(net::Stage::Headers, {}, status);
            f.until([&] { return f.wire.reads || f.wire.closes; });
            if (stop == net::Stage::Data) {
                f.ticks = 30000;
                f.worker->clockChanged();
            } else
                f.wire.event(stop);
            f.until([&] { return f.app.snapshot().phase == Phase::Waiting; });
            check(f.app.snapshot().wait == (status == 407 ? WaitReason::Proxy : WaitReason::Credentials) &&
                      !f.retry && f.wire.starts == 1,
                  "interrupted definitive HTTP status started network recovery");
            f.apply(f.app.dispatch(ConditionChanged{WaitReason::Network}));
            check(!f.app.snapshot().run && !f.retry, "network recovery bypassed account/proxy repair");
        }
    }
}
void cooldownDuringSave() {
    Fixture f;
    f.feed(1);
    f.upload();
    f.settings.language = "en";
    auto effects = f.app.dispatch(SettingsCommitted{1, 1, f.settings});
    for (auto &effect : effects)
        if (auto cut = std::get_if<CutAndDrain>(&effect))
            f.worker->cutAndDrain(*cut);
    check(f.app.snapshot().phase == Phase::Draining, "save must freeze the old generation");
    f.wire.event(net::Stage::Headers, {}, 502, "240");
    f.until([&] { return f.wire.reads > 0; });
    f.wire.event(net::Stage::Failed);
    f.until([&] { return !f.app.snapshot().run; });
    f.wire.event(net::Stage::Released);
    for (auto owner : {Owner::Endpoint, Owner::Processor})
        f.app.dispatch(Released{f.run, owner});
    f.until([&] { return f.retry.has_value(); });
    check(f.retry->due == TimePoint{} + 240s && f.app.snapshot().language == "en",
          "new saved target ignored old server limit");
    f.ticks = 240000;
    f.apply(f.app.dispatch(RetryDue{f.retry->session, f.retry->token}));
    auto next = f.app.snapshot().run;
    check(next && *next != f.run, "new target did not start at cooldown");
    f.app.inbox().observeCloudRepair(f.run, WaitReason::Proxy);
    f.app.inbox().observeRetryAfter(f.run, TimePoint{} + 1h);
    f.apply(f.app.dispatch(DesktopAvailable{false}));
    for (auto owner : {Owner::Endpoint, Owner::Route})
        f.app.dispatch(Released{*next, owner});
    f.apply(f.app.dispatch(DesktopAvailable{true}));
    check(f.app.snapshot().run && f.app.snapshot().run != next && f.wire.starts == 1,
          "stale response changed later recovery");
}
void interruptedCooldown() {
    cooldownDuringSave();
    for (unsigned status : {408u, 429u, 500u, 502u, 503u, 599u}) {
        Fixture f;
        f.feed(1);
        f.upload();
        f.feed(2);
        f.wire.event(net::Stage::Headers, {}, status, "180");
        f.until([&] { return f.wire.reads || f.wire.closes; });
        if (status == 502)
            f.app.inbox().observeRetryAfter(f.run, TimePoint{} + 30s);
        f.wire.event(net::Stage::Failed);
        f.until([&] { return f.retry.has_value(); });
        check(f.retry->due == TimePoint{} + 180s, "lost Retry-After after interrupted transient response");
        f.apply(f.app.dispatch(core::Sleep{}));
        f.apply(f.app.dispatch(Resume{}));
        f.wire.event(net::Stage::Released);
        for (auto owner : {Owner::Endpoint, Owner::Processor})
            f.app.dispatch(Released{f.run, owner});
        f.until([&] { return f.app.snapshot().outstandingOwners == 0; });
        f.ticks = 179999;
        f.apply(f.app.dispatch(DesktopAvailable{true}));
        f.apply(f.app.dispatch(ConditionChanged{WaitReason::Network}));
        check(!f.app.snapshot().run && f.retry->due == TimePoint{} + 180s && f.wire.starts == 1,
              "early resume");
        f.ticks = 180000;
        f.apply(f.app.dispatch(RetryDue{f.retry->session, f.retry->token}));
        check(f.app.snapshot().run && f.app.snapshot().run != f.run && f.wire.starts == 1,
              "cooldown expires once");
    }
}
void failures() {
    for (const auto &[status, body, reason] :
         {std::tuple{401, "{}", WaitReason::Credentials},
          {403, "{}", WaitReason::Credentials},
          {400, R"({"error":{"code":"api_key_expired"}})", WaitReason::Credentials},
          {429, R"({"error":{"code":"insufficient_quota"}})", WaitReason::AccountQuota},
          {429, "{}", WaitReason::Network},
          {503, "{}", WaitReason::Network},
          {400, "{}", WaitReason::Configuration},
          {407, "{}", WaitReason::Proxy}}) {
        Fixture f;
        f.feed(1);
        f.upload();
        f.feed(2);
        f.response(body, status, status == 503 ? "Thu, 01 Jan 1970 00:00:12 GMT" : "12");
        f.until([&] { return f.app.snapshot().phase == Phase::Waiting; });
        check(f.app.snapshot().wait == reason && f.wire.starts == 1, "failure class");
        if (reason == WaitReason::Network) {
            check(f.retry && f.retry->due == TimePoint{} + 12s, "retry deadline");
            if (status == 503)
                check(std::ranges::find(f.gaps, GapReason::ResultUnknown) != f.gaps.end(), "unknown 5xx");
            f.wire.event(net::Stage::Released);
            for (auto owner : {Owner::Endpoint, Owner::Processor})
                f.app.dispatch(Released{f.run, owner});
            f.until([&] { return f.app.snapshot().outstandingOwners == 0; });
            auto due = RetryDue{f.retry->session, f.retry->token};
            f.ticks = 11999;
            f.apply(f.app.dispatch(due));
            check(!f.app.snapshot().run, "early retry");
            f.ticks = 12000;
            f.apply(f.app.dispatch(due));
            check(f.app.snapshot().run && *f.app.snapshot().run != f.run && f.wire.starts == 1,
                  "old request replay");
        }
    }
    Fixture f;
    f.feed(1);
    f.upload();
    f.wire.event(net::Stage::Failed);
    f.until([&] { return f.retry.has_value(); });
    check(f.gaps.front() == GapReason::ResultUnknown && f.wire.starts == 1, "disconnect after write");
}
void consecutive() {
    Fixture f;
    f.feed(1);
    f.upload();
    f.feed(2);
    auto old = f.wire.sink;
    f.response("{}", 413);
    f.until([&] { return f.wire.closes && f.gaps.size() == 1; });
    check(f.wire.starts == 1 && f.app.snapshot().phase == Phase::Running, "413 settles one segment");
    check(desktop::sessionStatus(f.app.snapshot()).contains(QStringLiteral("缩短")),
          "first 413 lacks shortening guidance");
    f.wire.event(net::Stage::Released);
    f.until([&] { return f.wire.starts == 2; });
    old(1, net::Event{net::Stage::Failed});
    old(1, net::Event{net::Stage::Released});
    f.worker->enqueue({{f.run, 2}, {1, 16000, 1, 3}, 0, 2, std::make_shared<const std::vector<float>>(2)});
    f.upload();
    f.response("{}", 413);
    f.until([&] { return f.app.snapshot().wait == WaitReason::Configuration; });
    check(f.wire.starts == 2 && f.gaps.size() == 2 && !f.retry, "repeated encoding rejection");
    check(desktop::sessionStatus(f.app.snapshot()).contains(QStringLiteral("缩短")),
          "repeated 413 lacks repair guidance");
}
void observedCooldown() {
    Fixture f;
    f.feed(1);
    f.upload();
    f.wire.event(net::Stage::Headers, {}, 429, "20");
    f.until([&] { return f.wire.reads > 0; });
    f.apply(f.app.dispatch(Visibility{false}));
    f.wire.event(net::Stage::Released);
    for (auto owner : {Owner::Endpoint, Owner::Processor})
        f.app.dispatch(Released{f.run, owner});
    f.until([&] { return f.app.snapshot().outstandingOwners == 0; });
    f.apply(f.app.dispatch(Visibility{true}));
    check(!f.app.snapshot().run && f.retry && f.retry->due == TimePoint{} + 20s,
          "hide discarded observed Retry-After");
}
void lifecycle() {
    for (bool clear : {false, true}) {
        Fixture f;
        f.feed(1);
        f.upload();
        f.feed(2);
        f.wire.event(net::Stage::Headers, {}, 200);
        f.until([&] { return f.wire.reads > 0; });
        if (clear)
            f.apply(f.app.dispatch(ClearCredential{1}));
        else
            f.apply(f.app.dispatch(Visibility{false}));
        check(!f.wire.request.admit(net::Lane::Audio, [] {}), "send gate after revoke");
        f.until([&] { return f.wire.closes > 0; });
        auto held = f.app.snapshot().outstandingOwners;
        f.wire.event(net::Stage::Data, R"({"text":"late"})");
        f.wire.event(net::Stage::Data);
        f.wire.event(net::Stage::Released);
        f.until([&] { return f.app.snapshot().outstandingOwners < held; });
        check(f.app.history().entries().empty() && f.wire.starts == 1, "late reply");
    }
    for (bool empty : {false, true}) {
        Fixture f;
        if (!empty)
            check(f.app.inbox().publishCapture(f.run, {1, 16000, 1}, [] {}), "cutoff");
        f.settings.language = "en";
        auto effects = f.app.dispatch(SettingsCommitted{1, 1, f.settings});
        for (auto &e : effects)
            if (auto c = std::get_if<CutAndDrain>(&e))
                f.worker->cutAndDrain(*c);
        check(f.app.snapshot().phase == Phase::Draining, "premature drained");
        if (!empty) {
            f.feed(1);
            f.upload();
        }
        check(f.app.inbox().captureEnd(f.run, [](auto) {}), "capture end");
        check(f.app.inbox().endOfInput(f.run, [&](auto cutoff) { f.worker->end({f.run, cutoff}); }), "eof");
        if (!empty)
            f.response(R"({"text":"tail"})");
        f.until([&] { return !f.app.snapshot().run; });
        check(f.app.history().entries().size() == (empty ? 0 : 1) && f.wire.starts == (empty ? 0 : 1),
              "drain ordering");
        if (!empty) {
            auto held = f.app.snapshot().outstandingOwners;
            f.wire.event(net::Stage::Released);
            f.until([&] { return f.app.snapshot().outstandingOwners < held; });
        }
    }
}
int main(int argc, char **argv) {
    try {
        std::string test = argc > 1 ? argv[1] : "protocol";
        if (test == "protocol") {
            validateWire(16000);
            validateWire(480000);
        } else if (test == "capabilities")
            capabilities();
        else if (test == "invalid")
            invalid();
        else if (test == "limits")
            limits();
        else if (test == "ingress_identity")
            staleHeaderIngress();
        else if (test == "ingress_delay")
            delayedHeaderDispatch();
        else if (test == "ingress_certificate")
            failureIngress(WaitReason::Certificate);
        else if (test == "ingress_quota")
            failureIngress(WaitReason::AccountQuota);
        else if (test == "ingress_rate_limit") {
            failureIngress(WaitReason::Network);
            failureIngress(WaitReason::Network, ResponseEnd::Incomplete);
            failureIngress(WaitReason::Network, ResponseEnd::Oversized);
        } else if (test == "ingress_auth")
            headerIngress(403);
        else if (test == "ingress_cooldown")
            headerIngress(502);
        else if (test == "repair_wake")
            repairAcrossWake();
        else if (test == "interrupted_repair")
            interruptedRepair();
        else if (test == "interrupted_cooldown")
            interruptedCooldown();
        else if (test == "backoff")
            backoff();
        else if (test == "failures")
            failures();
        else if (test == "lifecycle") {
            observedCooldown();
            consecutive();
            lifecycle();
        } else
            throw std::runtime_error("unknown scenario");
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what();
        return 1;
    }
}
