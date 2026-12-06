#include "net/TransportDriver.h"
#include <QUrl>
#include <Windows.h>
#include <winhttp.h>
#include <algorithm>
#include <atomic>
#include <thread>

namespace myasr::net {
bool validToken(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= 33 && c <= 126; });
}
Admit admission(core::ResultInbox &inbox, core::RunKey run) {
    return [&inbox, run](Lane lane, const std::function<void()> &start) {
        return lane == Lane::Preparation ? inbox.initiatePreparation(run, start)
                                         : inbox.initiateAudio(run, start);
    };
}
namespace detail {
namespace {
struct Exchange {
    Request request;
    Sink sink;
    std::unique_ptr<Channel> channel;
    std::shared_ptr<Operation> main, wsWrite;
    unsigned redirects{};
    enum Phase { New, Upload, ResponseBody, Socket } phase{New};
    bool closing{}, retire{};
};
bool notify(const Sink &sink, Transfer id, Event event) noexcept {
    try {
        sink(id, std::move(event));
        return true;
    } catch (...) {
        return false;
    }
}

std::wstring widen(const std::string &s) { return {s.begin(), s.end()}; }

bool modelTarget(const std::string &address, Target &target) {
    if (!validToken(address) || address.find('\\') != address.npos)
        return false;
    auto url = QUrl::fromEncoded(QByteArray::fromStdString(address), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty() || url.authority().contains('@') ||
        url.hasFragment() || url.port(443) != 443)
        return false;
    target.host = QString::fromLatin1(QUrl::toAce(url.host())).toStdWString();
    if (target.host.empty())
        return false;
    target.path = url.path(QUrl::FullyEncoded).toStdWString();
    if (target.path.empty())
        target.path = L"/";
    if (url.hasQuery())
        target.path += L"?" + url.query(QUrl::FullyEncoded).toStdWString();
    return true;
}
bool targetFor(const Request &request, Target &target) {
    if (auto model = std::get_if<Download>(&request))
        return modelTarget(model->httpsUrl, target);
    auto file = std::get_if<FileRequest>(&request);
    auto &key = file ? file->bearer : std::get<RealtimeRequest>(request).bearer;
    if (!validToken(key))
        return false;
    target.host = L"api.openai.com";
    target.headers = L"Authorization: Bearer " + widen(key) + L"\r\n";
    if (file) {
        if (!file->admit || file->boundary.empty() || file->boundary.size() > 70 ||
            file->boundary.find_first_not_of(
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") != std::string::npos)
            return false;
        target.post = true;
        target.path = L"/v1/audio/transcriptions";
        target.length = file->bodyBytes;
        target.headers += L"Content-Type: multipart/form-data; boundary=" + widen(file->boundary) + L"\r\n";
    } else {
        if (!std::get<RealtimeRequest>(request).admit)
            return false;
        target.upgrade = true;
        target.path = L"/v1/realtime?intent=transcription";
    }
    return true;
}
class Executor final : public Transport {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Task> work;
    // Guarded by mutex across submission and executor startup for each id.
    std::map<Transfer, bool> cancellation;
    std::map<Transfer, Exchange> exchanges;
    std::unique_ptr<Driver> driver;
    std::atomic<Transfer> next{1};
    bool stopping{},sealed{};
    std::mutex shutdownMutex;
    std::thread worker;

    void post(Task task) {
        std::lock_guard lock(mutex);
        work.push_back(std::move(task));
        changed.notify_one();
    }
    void loop(Factory factory) {
        driver = factory([this](Task f) { post(std::move(f)); });
        for (;;) {
            Task task;
            {
                std::unique_lock lock(mutex);
                if (work.empty() && stopping && exchanges.empty())
                    break;
                changed.wait(lock, [&] { return !work.empty(); });
                task = std::move(work.front());
                work.pop_front();
            }
            task();
        }
        driver.reset();
    }
    void released(Transfer id) {
        auto &x = exchanges.at(id);
        x.channel.reset();
        x.main.reset();
        x.wsWrite.reset();
        if (!x.retire) {
            x.closing = false;
            open(id);
            return;
        }
        auto sink = std::move(x.sink);
        exchanges.erase(id);
        {
            std::lock_guard lock(mutex);
            cancellation.erase(id);
        }
        notify(sink, id, Event{Stage::Released});
    }
    void close(Transfer id, bool retire = true) {
        auto &x = exchanges.at(id);
        x.retire |= retire;
        if (x.closing)
            return;
        x.closing = true;
        if (x.channel)
            x.channel->close([this, id] { post([this, id] { released(id); }); });
        else
            released(id);
    }
    void fail(Transfer id, std::uint32_t code) {
        auto &x = exchanges.at(id);
        if (!x.closing)
            notify(x.sink, id, Event{Stage::Failed, code});
        close(id);
    }
    void open(Transfer id) {
        auto &x = exchanges.at(id);
        Target target;
        if (!targetFor(x.request, target))
            return fail(id, ERROR_INVALID_PARAMETER);
        std::uint32_t error{};
        x.channel = driver->open(target, error);
        if (error || !x.channel)
            return fail(id, error ? error : ERROR_INVALID_HANDLE);
        initiate(id, Kind::Send, target.upgrade ? Lane::Preparation : Lane::Audio, {});
    }
    bool redirect(Transfer id, const Response &response) {
        auto &x = exchanges.at(id);
        auto model = std::get_if<Download>(&x.request);
        if (!model || (response.status != 301 && response.status != 302 && response.status != 303 &&
                       response.status != 307 && response.status != 308))
            return false;
        Target verify;
        auto location = QUrl::fromEncoded(QByteArray::fromStdString(response.location), QUrl::StrictMode);
        auto base = QUrl::fromEncoded(QByteArray::fromStdString(model->httpsUrl));
        auto url = base.resolved(location).toEncoded().toStdString();
        if (++x.redirects > 5 || !validToken(response.location) ||
            response.location.find('\\') != std::string::npos || !location.isValid() ||
            !modelTarget(url, verify)) {
            fail(id, ERROR_WINHTTP_REDIRECT_FAILED);
        } else {
            model->httpsUrl = std::move(url);
            x.phase = Exchange::New;
            close(id, false);
        }
        return true;
    }
    void complete(Transfer id, const std::shared_ptr<Operation> &op, Completion result) {
        auto it = exchanges.find(id);
        if (it == exchanges.end() || it->second.closing)
            return;
        auto &x = it->second;
        auto &slot = op->kind == Kind::WsWrite ? x.wsWrite : x.main;
        if (slot != op)
            return;
        slot.reset();
        if (result.error)
            return fail(id, result.error);
        Event e;
        switch (op->kind) {
        case Kind::Send:
            x.phase = Exchange::Upload;
            if (x.redirects) {
                initiate(id, Kind::Headers, Lane::Audio, {});
                return;
            }
            e.stage = Stage::Sent;
            break;
        case Kind::Write:
        case Kind::WsWrite:
            if (result.count != op->outgoing->size())
                return fail(id, ERROR_WRITE_FAULT);
            e.stage = Stage::Written;
            e.count = result.count;
            break;
        case Kind::Headers: {
            Response response;
            if (auto err = x.channel->response(response))
                return fail(id, err);
            if (redirect(id, response))
                return;
            e.status = response.status;
            e.retryAfter = std::move(response.retryAfter);
            if (e.status == 101 && std::holds_alternative<RealtimeRequest>(x.request)) {
                if (auto err = x.channel->upgrade())
                    return fail(id, err);
                e.stage = Stage::Upgraded;
                x.phase = Exchange::Socket;
            } else {
                e.stage = Stage::Headers;
                x.phase = Exchange::ResponseBody;
            }
            break;
        }
        case Kind::Read:
        case Kind::WsRead:
            if (result.count > op->incoming.size())
                return fail(id, ERROR_INVALID_DATA);
            op->incoming.resize(result.count);
            e.stage = Stage::Data;
            e.data = std::move(op->incoming);
            e.frame = result.frame;
            break;
        }
        if (!notify(x.sink, id, std::move(e)))
            close(id);
    }
    void initiate(Transfer id, Kind kind, Lane lane, Buffer buffer) {
        auto it = exchanges.find(id);
        if (it == exchanges.end() || it->second.closing)
            return;
        auto &x = it->second;
        if (kind == Kind::Read && x.phase == Exchange::Socket)
            kind = Kind::WsRead;
        if (kind == Kind::Write && x.phase == Exchange::Socket)
            kind = Kind::WsWrite;
        auto &slot = kind == Kind::WsWrite ? x.wsWrite : x.main;
        if (slot || (kind == Kind::Headers && x.phase != Exchange::Upload) ||
            (kind == Kind::Write &&
             (x.phase != Exchange::Upload || !std::holds_alternative<FileRequest>(x.request))) ||
            (kind == Kind::Read && x.phase != Exchange::ResponseBody))
            return fail(id, ERROR_INVALID_STATE);
        if ((kind == Kind::Write || kind == Kind::WsWrite) &&
            (!buffer || buffer->empty() || buffer->size() > MAXDWORD))
            return fail(id, ERROR_INVALID_PARAMETER);
        auto op = std::make_shared<Operation>(Operation{kind, std::move(buffer), {}});
        if (kind == Kind::Read || kind == Kind::WsRead)
            op->incoming.resize(std::holds_alternative<Download>(x.request) ? 65536 : 16384);
        Finish done = [this, id, op](Completion c) { post([this, id, op, c] { complete(id, op, c); }); };
        slot = op;
        std::uint32_t error{};
        auto start = [&] { error = x.channel->initiate(op, std::move(done)); };
        if (kind == Kind::Send || kind == Kind::Write || kind == Kind::WsWrite) {
            const Admit *gate = nullptr;
            if (auto file = std::get_if<FileRequest>(&x.request)) {
                gate = &file->admit;
                lane = Lane::Audio;
            }
            if (auto realtime = std::get_if<RealtimeRequest>(&x.request))
                gate = &realtime->admit;
            if (gate) {
                try {
                    if (!(*gate)(lane, start))
                        error = ERROR_OPERATION_ABORTED;
                } catch (...) {
                    error = ERROR_UNHANDLED_EXCEPTION;
                }
            } else
                start();
        } else
            start();
        if (error)
            complete(id, op, {error});
    }

public:
    explicit Executor(Factory factory) : worker([this, f = std::move(factory)] { loop(f); }) {}
    ~Executor() override { shutdown(); }
    void shutdown() override {
        std::lock_guard shutdownLock(shutdownMutex);
        if (!worker.joinable()) return;
        {
            std::lock_guard lock(mutex);
            sealed=true;
        }
        post([this] {
            stopping = true;
            std::vector<Transfer> ids;
            for (auto &kv : exchanges)
                ids.push_back(kv.first);
            for (auto id : ids)
                close(id);
        });
        worker.join();
    }
    Transfer start(Request r, Sink sink) override {
        if (!sink)
            return 0;
        const auto id = next++;
        std::lock_guard lock(mutex);
        if (sealed) return 0;
        cancellation.emplace(id, false);
        work.emplace_back([this, id, r = std::move(r), sink = std::move(sink)]() mutable {
            exchanges.emplace(id, Exchange{std::move(r), std::move(sink)});
            bool cancelled;
            {
                std::lock_guard lock(mutex);
                cancelled = cancellation.at(id);
            }
            if (stopping || cancelled)
                close(id);
            else
                open(id);
        });
        changed.notify_one();
        return id;
    }
    void write(Transfer id, Buffer b, Lane lane) override {
        post([this, id, b = std::move(b), lane] { initiate(id, Kind::Write, lane, b); });
    }
    void read(Transfer id) override {
        post([this, id] { initiate(id, Kind::Read, Lane::Audio, {}); });
    }
    void headers(Transfer id) override {
        post([this, id] { initiate(id, Kind::Headers, Lane::Audio, {}); });
    }
    void cancel(Transfer id) override {
        std::lock_guard lock(mutex);
        auto it = cancellation.find(id);
        if (it == cancellation.end() || std::exchange(it->second, true))
            return;
        work.emplace_front([this, id] {
            if (exchanges.contains(id))
                close(id);
        });
        changed.notify_one();
    }
};
} // namespace
std::unique_ptr<Transport> makeTransport(Factory f) { return std::make_unique<Executor>(std::move(f)); }
} // namespace detail
} // namespace myasr::net
