#include "local/WhisperWorker.h"
#include "core/SessionController.h"
#include <windows.h>
#include <QFile>
#include <QScopeGuard>
#include <QJsonDocument>
#include <QJsonObject>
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
    SessionController app{std::chrono::steady_clock::now, [] {}};
    std::atomic_int returns{};
    WhisperWorker worker;
    RunKey run;
    int dropped{}, timeouts{};
    Fixture(EngineFactory factory, const wchar_t *path = L"NUL") : worker(app.inbox(), std::move(factory)) {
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
int controlled(bool watchdog) {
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
    if (watchdog) {
        f.until([&] { return f.timeouts == 1 && aborted; }, 18s);
    } else {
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
    const auto refs = QJsonDocument::fromJson(reference.readAll()).object();
    unsigned seq = 0;
    for (auto key : refs.keys()) {
        QFile wav(folder + "/" + key + ".wav");
        require(wav.open(QIODevice::ReadOnly), "fixture");
        auto bytes = wav.readAll();
        require(bytes.startsWith("RIFF") && bytes.mid(8, 4) == "WAVE", "RIFF WAVE header");
        const auto at = bytes.indexOf("data");
        require(at >= 12 && at + 8 <= bytes.size(), "WAV data");
        std::vector<float> samples;
        for (auto i = at + 8; i + 1 < bytes.size(); i += 2) {
            const auto v = uint8_t(bytes[i]) | (uint8_t(bytes[i + 1]) << 8);
            samples.push_back(static_cast<int16_t>(v) / 32768.f);
        }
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
        if (key == "rain")
            require(text.contains(QStringLiteral("明日は雨です")) &&
                        text.contains(QStringLiteral("駅まで一緒に行きましょう")),
                    "rain wording");
    }
    return 0;
}
int main(int argc, char **argv) {
    try {
        return argc == 1                            ? controlled(false)
               : std::string(argv[1]) == "watchdog" ? controlled(true)
               : std::string(argv[1]) == "drain"    ? drain()
                                                    : real();
    } catch (const std::exception &e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
