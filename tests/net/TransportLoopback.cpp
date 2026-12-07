#include <winsock2.h>
#include <ws2tcpip.h>
#include <QCryptographicHash>
#include <QList>
#include "../support/FakeTransport.h"
#include <iostream>
#include <algorithm>
#include <string_view>

namespace myasr::net::detail {
std::unique_ptr<Driver> loopbackDriver(Post, std::uint16_t);
}
using namespace myasr::test;
namespace {
// One fixture per executable. All samples are weak references to the real
// objects. Only the deliberately delayed OS callback retains strong ownership.
struct Ownership {
    std::mutex mutex;
    std::vector<std::weak_ptr<void>> requests, sockets, operations, callbacks;
    Mailbox<bool> finalHandle;
    Mailbox<Task> delayed;
    std::atomic_bool deferNext{};
    std::weak_ptr<Task> heldCallback;
    void sample(std::vector<std::weak_ptr<void>> &set, std::weak_ptr<void> value) {
        std::lock_guard lock(mutex);
        set.push_back(std::move(value));
    }
    Post observe(Post post) {
        return [this, post](Task task) {
            auto callback = std::make_shared<Task>(std::move(task));
            sample(callbacks, callback);
            Task deliver = [post, callback] { post([callback] { (*callback)(); }); };
            if (deferNext.exchange(false)) {
                {
                    std::lock_guard lock(mutex);
                    heldCallback = callback;
                }
                delayed.put(std::move(deliver));
            } else
                deliver();
        };
    }
    static bool allExpired(const std::vector<std::weak_ptr<void>> &refs) {
        return std::all_of(refs.begin(), refs.end(), [](const auto &v) { return v.expired(); });
    }
    void checkRelease(bool ws, bool rejected) {
        std::lock_guard lock(mutex);
        if (requests.size() != 1 || sockets.size() != unsigned(ws && !rejected) ||
            operations.size() != (rejected ? 2u : ws ? 5u : 4u) ||
            callbacks.size() < (rejected ? 3u : 4u) || !allExpired(requests) || !allExpired(sockets) ||
            !allExpired(operations) || !allExpired(callbacks)) {
            std::cerr << "Released without complete, expired native context/operation/callback evidence\n";
            std::exit(1);
        }
    }
    void checkHeld(bool ws) {
        std::lock_guard lock(mutex);
        if (allExpired(ws ? sockets : requests) || operations.empty() || operations.back().expired() ||
            heldCallback.expired()) {
            std::cerr << "delayed callback lost its context, operation, or queue ownership\n";
            std::exit(1);
        }
    }
} ownership;
class ObserveChannel final : public Channel {
    std::unique_ptr<Channel> inner;
    Mailbox<Kind> &initiated;

public:
    ObserveChannel(std::unique_ptr<Channel> c, Mailbox<Kind> &q) : inner(std::move(c)), initiated(q) {}
    std::uint32_t initiate(std::shared_ptr<Operation> op, Finish done) override {
        ownership.sample(ownership.operations, op);
        auto error = inner->initiate(op, std::move(done));
        if (!error && (op->kind == Kind::Read || op->kind == Kind::WsRead))
            initiated.put(op->kind);
        return error;
    }
    std::uint32_t response(Response &r) override { return inner->response(r); }
    std::uint32_t upgrade() override { return inner->upgrade(); }
    void close(Task done) override { inner->close(std::move(done)); }
};
class ObserveDriver final : public Driver {
    std::unique_ptr<Driver> inner;
    Mailbox<Kind> &initiated;

public:
    ObserveDriver(std::unique_ptr<Driver> d, Mailbox<Kind> &q) : inner(std::move(d)), initiated(q) {}
    std::unique_ptr<Channel> open(const Target &t, std::uint32_t &err) override {
        auto channel = inner->open(t, err);
        if (!channel)
            return {};
        return std::make_unique<ObserveChannel>(std::move(channel), initiated);
    }
};
struct Winsock {
    Winsock() {
        WSADATA info{};
        if (WSAStartup(MAKEWORD(2, 2), &info))
            throw std::runtime_error("WSAStartup");
    }
    ~Winsock() { WSACleanup(); }
};
struct Socket {
    SOCKET value;
    ~Socket() {
        if (value != INVALID_SOCKET)
            closesocket(value);
    }
};
void sendAll(SOCKET socket, const QByteArray &bytes) {
    int offset{};
    while (offset < bytes.size()) {
        int n = send(socket, bytes.data() + offset, int(bytes.size()) - offset, 0);
        if (n <= 0)
            throw std::runtime_error("server write failed");
        offset += n;
    }
}
QByteArray requestHeaders(SOCKET peer) {
    QByteArray request;
    while (!request.contains("\r\n\r\n") && request.size() < 8192) {
        char part[1024];
        auto n = recv(peer, part, sizeof(part), 0);
        if (n <= 0)
            throw std::runtime_error("server read failed");
        request.append(part, n);
    }
    return request;
}
void expect(Event e, Stage stage) {
    if (e.stage != stage)
        throw std::runtime_error("unexpected stage " + std::to_string(int(e.stage)) + " native error " +
                                 std::to_string(e.error));
}
} // namespace
namespace myasr::net::detail {
void observeNativeContext(bool ws, std::weak_ptr<void> ctx) {
    ownership.sample(ws ? ownership.sockets : ownership.requests, std::move(ctx));
}
void observeFinalHandle(bool ws) { ownership.finalHandle.put(ws); }
} // namespace myasr::net::detail
int main(int argc, char **argv) try {
    const bool ws = argc > 1 && std::string_view(argv[1]) == "websocket";
    const std::string_view mode = argc > 2 ? argv[2] : "";
    const unsigned rejected = ws && mode == "unauthorized" ? 401 : ws && mode == "forbidden" ? 403 : 0;
    const bool delay = mode == "delay";
    Winsock winsock;
    Socket listener{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int len = sizeof(local);
    if (bind(listener.value, (sockaddr *)&local, len) ||
        getsockname(listener.value, (sockaddr *)&local, &len) || listen(listener.value, 1))
        throw std::runtime_error("cannot bind disposable loopback listener");
    Mailbox<Event> events;
    Mailbox<Kind> initiated;
    auto t = makeTransport([&, port = ntohs(local.sin_port)](Post p) {
        return std::make_unique<ObserveDriver>(loopbackDriver(ownership.observe(std::move(p)), port),
                                               initiated);
    });
    Request target = Download{"https://fixture.invalid/file"};
    if (ws)
        target = RealtimeRequest{"fixture", [](Lane, const Task &start) {
                                     start();
                                     return true;
                                 }};
    auto id = t->start(std::move(target), [&](Transfer, Event e) {
        if (e.stage == Stage::Released)
            ownership.checkRelease(ws, rejected != 0);
        events.put(std::move(e));
    });
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(listener.value, &readable);
    timeval timeout{5, 0};
    if (select(0, &readable, nullptr, nullptr, &timeout) != 1)
        throw std::runtime_error("no loopback connection");
    Socket peer{accept(listener.value, nullptr, nullptr)};
    DWORD ms = 4000;
    setsockopt(peer.value, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&ms), sizeof(ms));
    auto request = requestHeaders(peer.value);
    if (rejected) {
        if (!request.toLower().contains("upgrade: websocket"))
            throw std::runtime_error("missing WebSocket upgrade");
        const QByteArray start = rejected == 401
            ? "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Bearer\r\n"
            : "HTTP/1.1 403 Forbidden\r\n";
        // The client can stop at headers without blocking on an unreadable body.
        sendAll(peer.value, start + "Content-Length: 7\r\n\r\n");
    } else if (ws) {
        QByteArray key;
        for (auto line : request.split('\n')) {
            if (line.toLower().startsWith("sec-websocket-key:"))
                key = line.mid(line.indexOf(':') + 1).trimmed();
        }
        if (key.isEmpty())
            throw std::runtime_error("missing handshake key");
        auto accept =
            QCryptographicHash::hash(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", QCryptographicHash::Sha1)
                .toBase64();
        sendAll(peer.value, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: "
                            "Upgrade\r\nSec-WebSocket-Accept: " +
                                accept + "\r\n\r\n");
    } else {
        sendAll(peer.value, "HTTP/1.1 200 OK\r\nContent-Length: 999999\r\n\r\n" + QByteArray(65536, 'x'));
    }
    expect(events.get(), Stage::Sent);
    t->headers(id);
    if (rejected) {
        auto response = events.get();
        expect(response, Stage::Headers);
        if (response.status != rejected)
            throw std::runtime_error("lost upgrade HTTP status");
        t->cancel(id);
        expect(events.get(), Stage::Released);
        return 0;
    }
    expect(events.get(), ws ? Stage::Upgraded : Stage::Headers);
    t->read(id);
    initiated.get();
    if (ws) {
        t->write(id, std::make_shared<Bytes>(1, 'z'), Lane::Preparation);
        auto written = events.get();
        expect(written, Stage::Written);
        if (written.count != 1)
            throw std::runtime_error("WebSocket write count");
        sendAll(peer.value, QByteArray::fromHex("810179"));
        auto data = events.get();
        if (data.frame != Frame::Text || data.data != Bytes{'y'})
            throw std::runtime_error("WebSocket text read");
    } else if (events.get().data != Bytes(65536, 'x'))
        throw std::runtime_error("streamed body mismatch");
    if (delay && ws && ownership.finalHandle.get() != false)
        throw std::runtime_error("upgrade request did not retire");
    ownership.deferNext = delay;
    t->read(id);
    initiated.get();
    Task resume;
    if (delay) {
        sendAll(peer.value, ws ? QByteArray::fromHex("810161") : QByteArray(65536, 'b'));
        resume = ownership.delayed.get();
    }
    t->cancel(id);
    t->cancel(id);
    if (delay) {
        if (ownership.finalHandle.get() != ws)
            throw std::runtime_error("unexpected final native handle");
        ownership.checkHeld(ws);
        resume();
        resume = {};
    }
    expect(events.get(), Stage::Released);
    t.reset();
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
