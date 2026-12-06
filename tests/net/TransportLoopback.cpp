#include <winsock2.h>
#include <ws2tcpip.h>
#include <QCryptographicHash>
#include <QList>
#include "../support/FakeTransport.h"
#include <iostream>

namespace myasr::net::detail {
std::unique_ptr<Driver> loopbackDriver(Post, std::uint16_t);
}
using namespace myasr::test;
namespace {
class ObserveChannel final : public Channel {
    std::unique_ptr<Channel> inner;
    Mailbox<Kind> &initiated;

public:
    ObserveChannel(std::unique_ptr<Channel> c, Mailbox<Kind> &q) : inner(std::move(c)), initiated(q) {}
    std::uint32_t initiate(std::shared_ptr<Operation> op, Finish done) override {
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
int main(int argc, char **) try {
    const bool ws = argc > 1;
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
        return std::make_unique<ObserveDriver>(loopbackDriver(std::move(p), port), initiated);
    });
    Request target = Download{"https://fixture.invalid/file"};
    if (ws)
        target = RealtimeRequest{"fixture", [](Lane, const Task &start) {
                                     start();
                                     return true;
                                 }};
    auto id = t->start(std::move(target), [&](Transfer, Event e) { events.put(std::move(e)); });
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
    if (ws) {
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
    t->read(id);
    initiated.get();
    t->cancel(id);
    t->cancel(id);
    expect(events.get(), Stage::Released);
    t.reset();
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
