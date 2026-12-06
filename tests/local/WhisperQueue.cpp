#include "local/WhisperWorker.h"
#include "local/WhisperOptions.h"
#include "core/SessionController.h"
#include <windows.h>
#include <QFile>
#include <QScopeGuard>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>

#include <thread>
using namespace myasr::local;
using namespace std::chrono_literals;

void require(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
struct Fixture {
    SessionController app;
    std::atomic_int returns{};
    WhisperWorker worker;
    RunKey run;
    int dropped{}, timeouts{};
    std::vector<InferenceStarted> starts;
    Fixture(EngineFactory factory, const wchar_t *path = L"NUL", Clock clock = std::chrono::steady_clock::now)
        : app(std::move(clock), [] {}), worker(app.inbox(), std::move(factory)) {
        app.dispatch(SettingsLoaded{});
        app.dispatch(DesktopAvailable{true});
        run = *app.snapshot().run;
        HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        require(file != INVALID_HANDLE_VALUE, "model file open");
        worker.prepare(std::make_shared<ModelLease>(run, file, [this] { ++returns; }), "ja");
        app.dispatch(EndpointReady{run, {1, 16000, 1, SampleEncoding::Float, 32, 32, 0, 4}});
        app.dispatch(ProcessorReady{run});
        until([&] { return app.snapshot().phase == Phase::Starting; });
        app.dispatch(Started{run});
    }
    ~Fixture() { worker.cancel(run); }
    void apply(Effects effects) {
        for (auto &e : effects) {
            if (auto p = std::get_if<InferenceStarted>(&e))
                starts.push_back(*p);
            if (auto p = std::get_if<ReportGap>(&e)) {
                dropped += p->reason == GapReason::QueueDropped;
                timeouts += p->reason == GapReason::Timeout;
            }
            if (auto p = std::get_if<CancelRun>(&e))
                worker.cancel(p->run);
        }
    }
    template <class F> void until(F predicate, std::chrono::seconds limit = 8s) {
        const auto deadline = std::chrono::steady_clock::now() + limit;
        while (!predicate()) {
            apply(app.consumeBatch());
            require(std::chrono::steady_clock::now() < deadline, "condition timed out");
            std::this_thread::sleep_for(2ms);
        }
    }
    uint64_t offset{};
    void feed(unsigned seq, std::vector<float> samples) {
        auto begin = offset;
        offset += samples.size();
        require(app.inbox().publish(Open{{run, seq}, {1, 16000, begin}, "ja"}), "open admission");
        require(app.inbox().initiateAudio(
                    run,
                    [&] {
                        worker.enqueue({{run, seq},
                                        {1, 16000, begin, offset},
                                        begin,
                                        offset,
                                        std::make_shared<const std::vector<float>>(std::move(samples))});
                    }),
                "segment admission");
    }
};
int controlled() {
    std::atomic_bool entered{}, aborted{}, unblock{};
    Fixture f([&](ModelLease &, const std::string &) -> Decode {
        return [&](const Segment &, const std::atomic_bool &stop) -> Decoded {
            entered = true;
            while (!unblock) {
                if (stop)
                    aborted = true;
                std::this_thread::sleep_for(1ms);
            }
            return std::string(" はい。");
        };
    });
    auto release = qScopeGuard([&] { unblock = true; });
    f.feed(1, {1});
    f.until([&] { return entered.load(); });
    for (unsigned seq = 2; seq <= 18; ++seq)
        f.feed(seq, {1});
    f.until([&] { return f.dropped == 1; });
    f.feed(19, std::vector<float>(480000, 1));
    f.until([&] { return f.dropped == 17; });
    f.until([&] { return f.dropped == 18; }); // timer fires even though inference is blocked
    {
        f.apply(f.app.dispatch(SettingsCommitted{1, 1, [] {
                                                     SessionSettings s;
                                                     s.localModel = "tiny-q5_1";
                                                     return s;
                                                 }()}));
        f.apply(f.app.dispatch(Navigate{HistoryDirection::Previous}));
        f.apply(f.app.dispatch(DesktopAvailable{false}));
        f.until([&] { return aborted.load(); });
    }
    require(f.returns == 0, "lease returned before real decode returned");
    unblock = true;
    f.until([&] { return f.returns == 1; });
    require(f.app.history().entries().empty(), "late Final entered history");
    return 0;
}
int watchdog() {
    for (bool deliverTimer : {false, true}) {
        std::atomic_int ticks{}, calls{}, permit{};
        std::atomic_bool sawAbort{};
        Fixture f(
            [&](ModelLease &, const std::string &) -> Decode {
                return [&](const Segment &segment, const std::atomic_bool &stop) -> Decoded {
                    ++calls;
                    while (permit.load() < int(segment.turn.seq)) {
                        if (stop)
                            sawAbort = true;
                        std::this_thread::sleep_for(1ms);
                    }
                    return std::string("はい");
                };
            },
            L"NUL", [&] { return TimePoint{} + std::chrono::milliseconds(ticks.load()); });
        auto release = qScopeGuard([&] { permit = 2; });
        f.feed(1, {1});
        f.feed(2, std::vector<float>(160000, 1));
        f.until([&] { return calls == 1 && f.starts.size() == 1; });
        require(f.starts[0].started == TimePoint{} && f.starts[0].deadline == TimePoint{} + 15s,
                "first deadline");
        ticks = 14999;
        permit = 1;
        // Leave the GUI unpumped until the second real call has started.
        const auto waitEnd = std::chrono::steady_clock::now() + 2s;
        while (calls != 2 && std::chrono::steady_clock::now() < waitEnd)
            std::this_thread::yield();
        require(calls == 2, "second decode");
        ticks = 15000;
        f.app.inbox().checkInferenceDeadline({f.run, 1});
        f.until([&] { return f.starts.size() == 2 && f.app.history().entries().size() == 1; });
        const auto second = f.starts.back();
        require(second.turn == TurnKey{f.run, 2} && second.started == TimePoint{} + 14999ms &&
                    second.deadline == TimePoint{} + 44999ms,
                "per-turn 3x deadline");
        ticks = 44998;
        f.app.inbox().checkInferenceDeadline(second.turn);
        f.app.inbox().checkInferenceDeadline({RunKey{f.run.session, f.run.generation + 1}, 2});
        require(!sawAbort && f.timeouts == 0, "stale or early timer");
        ticks = 44999;
        f.app.inbox().checkInferenceDeadline({f.run, 1});
        f.app.inbox().checkInferenceDeadline({RunKey{f.run.session, f.run.generation + 1}, 2});
        f.apply(f.app.consumeBatch());
        require(!sawAbort && f.timeouts == 0, "wrong timer expired an active turn");
        if (deliverTimer) {
            f.app.inbox().checkInferenceDeadline(second.turn);
            f.until([&] { return sawAbort.load(); });
            require(!f.returns, "premature physical release");
        }
        permit = 2; // other case returns at the deadline before any GUI timer fires
        f.until([&] { return f.returns == 1 && f.timeouts == 1; });
        f.app.inbox().checkInferenceDeadline(second.turn);
        f.apply(f.app.consumeBatch());
        require(f.timeouts == 1 && f.app.history().entries().size() == 1, "late final or duplicate timeout");
    }
    return 0;
}
int drain() {
    std::atomic_int calls{};
    std::atomic_bool unblock{};
    Fixture f([&](ModelLease &, const std::string &) -> Decode {
        return [&](const Segment &s, const std::atomic_bool &) -> Decoded {
            ++calls;
            while (!unblock)
                std::this_thread::sleep_for(1ms);
            return s.turn.seq == 1 ? std::string(" はい。") : std::string("はい。 ");
        };
    });
    auto release = qScopeGuard([&] { unblock = true; });
    f.feed(1, {1});
    f.until([&] { return calls == 1; });
    f.feed(2, {1});
    require(f.app.inbox().publishCapture(f.run, {1, 16000, 2}, [] {}), "source cutoff");
    SessionSettings settings;
    settings.localModel = "tiny-q5_1";
    f.apply(f.app.dispatch(SettingsCommitted{1, 1, settings}));
    require(f.app.inbox().captureEnd(f.run, [](auto) {}), "capture end");
    require(f.app.inbox().endOfInput(f.run, [&](auto end) { f.worker.end({f.run, end}); }), "end of input");
    require(f.app.snapshot().phase == Phase::Draining, "drain completed before final");
    unblock = true;
    f.until([&] { return f.returns == 1; });
    require(calls == 2 && f.app.history().entries().size() == 2, "drained dropped queued finals");
    auto &history = f.app.history().entries();
    require(history.front().originalUtf8 == " はい。" && history.back().originalUtf8 == "はい。 ",
            "original text changed");
    return 0;
}
const QStringList fixtureNames{"dialogue",       "last-utterance", "rain", "rain-with-background",
                               "repeated-reply", "short-reply"};
QJsonObject references(QByteArray bytes) {
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(bytes, &error);
    require(error.error == QJsonParseError::NoError && doc.isObject(), "invalid reference JSON");
    auto refs = doc.object();
    require(refs.size() == fixtureNames.size(), "reference must contain all six named clips");
    for (const auto &name : fixtureNames) {
        const auto value = refs.value(name);
        require(value.isString() && !value.toString().trimmed().isEmpty(), "missing reference text");
    }
    return refs;
}
std::vector<float> readWave(const QByteArray &bytes) {
    require(bytes.size() >= 12 && bytes.startsWith("RIFF") && bytes.mid(8, 4) == "WAVE", "RIFF WAVE header");
    const auto *raw = bytes.constData();
    auto word = [&](qsizetype i) { return qFromLittleEndian<quint16>(raw + i); };
    auto dword = [&](qsizetype i) { return qFromLittleEndian<quint32>(raw + i); };
    require(dword(4) == bytes.size() - 8, "RIFF length");
    bool format = false;
    std::vector<float> samples;
    for (qsizetype pos = 12; pos < bytes.size();) {
        require(bytes.size() - pos >= 8, "truncated WAV chunk");
        const auto id = bytes.mid(pos, 4);
        const qsizetype size = dword(pos + 4);
        pos += 8;
        require(size + (size % 2) <= bytes.size() - pos, "truncated WAV payload");
        if (id == "fmt ") {
            require(!format && size >= 16 && word(pos) == 1 && word(pos + 2) == 1 &&
                        dword(pos + 4) == 16000 && dword(pos + 8) == 32000 && word(pos + 12) == 2 &&
                        word(pos + 14) == 16,
                    "expected 16k mono PCM16");
            format = true;
        } else if (id == "data") {
            require(format && samples.empty() && size > 0 && size <= 960000 && size % 2 == 0,
                    "invalid PCM data");
            samples.reserve(size / 2);
            for (qsizetype i = 0; i < size; i += 2)
                samples.push_back(qFromLittleEndian<qint16>(raw + pos + i) / 32768.f);
        }
        pos += size + (size % 2);
    }
    require(std::any_of(samples.begin(), samples.end(), [](float v) { return v != 0; }),
            "empty or silent clip");
    return samples;
}
int contract() {
    std::atomic_bool stop{};
    const auto params = detail::decodeParams("ja", stop);
    require(params.strategy == WHISPER_SAMPLING_GREEDY && params.temperature == 0 &&
                params.temperature_inc == 0 && params.greedy.best_of == 1 && params.no_context &&
                !params.translate && !params.detect_language && !params.vad,
            "expected single-decoder fixed zero-temperature greedy");
    auto rejects = [](auto action) {
        try {
            action();
        } catch (const std::runtime_error &) {
            return true;
        }
        return false;
    };
    QJsonObject refs;
    for (const auto &key : fixtureNames)
        refs.insert(key, "はい");
    require(references(QJsonDocument(refs).toJson()) == refs, "valid manifest");
    for (auto invalid : {"{", "[]", "{}", R"({"rain":"雨"})"})
        require(rejects([&] { references(invalid); }), "incomplete manifest accepted");
    refs.insert("rain", " ");
    require(rejects([&] { references(QJsonDocument(refs).toJson()); }), "blank reference accepted");
    const auto pcm = QByteArray::fromHex(
        "524946462600000057415645666d74201000000001000100803e0000007d00000200100064617461020000000040");
    require(readWave(pcm) == std::vector<float>{0.5f}, "valid mono PCM16");
    for (auto offset : {4, 20, 22, 24, 28, 32, 34, 40}) {
        auto bad = pcm;
        bad[offset] = char(uint8_t(bad[offset]) + 1);
        require(rejects([&] { readWave(bad); }), "bad header accepted");
    }
    require(rejects([&] { readWave(pcm.chopped(1)); }), "truncated wave accepted");
    return 0;
}
int real() {
    const auto model = qEnvironmentVariable("MYASR_BASE_MODEL").toStdWString();
    const auto folder = qEnvironmentVariable("MYASR_AUDIO_FIXTURES");
    if (model.empty() || folder.isEmpty())
        return 77;
    std::atomic<double> decodeSeconds{};
    Fixture f(
        [&](ModelLease &lease, const std::string &language) -> Decode {
            auto engine = whisperEngine(lease, language);
            if (!engine)
                return {};
            return [&, engine = std::move(engine)](const Segment &segment, const std::atomic_bool &abort) {
                const auto start = std::chrono::steady_clock::now();
                auto result = engine(segment, abort);
                decodeSeconds =
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                return result;
            };
        },
        model.c_str());
    QFile reference(folder + "/reference.json");
    require(reference.open(QIODevice::ReadOnly), "references");
    const auto refs = references(reference.readAll());
    std::string firstShort;
    unsigned seq = 0;
    // Replay one real clip twice through the same no-context engine.
    for (auto key : fixtureNames + QStringList{"short-reply"}) {
        QFile wav(folder + "/" + key + ".wav");
        require(wav.open(QIODevice::ReadOnly), "fixture");
        auto samples = readWave(wav.readAll());
        const double seconds = samples.size() / 16000.;
        auto start = std::chrono::steady_clock::now();
        f.feed(++seq, std::move(samples));
        f.until([&] { return f.app.history().entries().size() == seq; }, 60s);
        auto text = QString::fromStdString(f.app.history().entries().back().originalUtf8);
        const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::cout << key.toStdString() << " duration=" << seconds << " workerWall=" << elapsed
                  << " decode=" << decodeSeconds.load() << " ratio=" << decodeSeconds.load() / seconds
                  << " exact=" << (text == refs.value(key).toString()) << " output=" << text.toStdString()
                  << std::endl;
        require(!text.trimmed().isEmpty(), "blank recognition");
        if (key == "short-reply") {
            require(text.contains(QStringLiteral("はい")), "short reply missing");
            if (firstShort.empty())
                firstShort = text.toStdString();
            else
                require(firstShort == text.toStdString(), "fixed greedy replay differed");
        }
        if (key == "dialogue")
            require(text.contains(QStringLiteral("日本語の字幕")), "dialogue wording");
        if (key == "last-utterance")
            require(text.contains(QStringLiteral("終わり")), "tail wording");
        if (key == "repeated-reply")
            require(text.count(QStringLiteral("はい")) >= 2, "repeated replies missing");
        if (key.startsWith("rain"))
            require(text.contains(QStringLiteral("明日は雨です")) &&
                        text.contains(QStringLiteral("駅まで一緒に行きましょう")),
                    "rain wording");
    }
    return 0;
}
int main(int argc, char **argv) {
    try {
        return argc == 1                            ? controlled()
               : std::string(argv[1]) == "watchdog" ? watchdog()
               : std::string(argv[1]) == "drain"    ? drain()
               : std::string(argv[1]) == "contract" ? contract()
                                                    : real();
    } catch (const std::exception &e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
