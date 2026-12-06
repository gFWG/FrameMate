#include "../support/FakeTransport.h"
#include <iostream>
#include <future>
using namespace myasr::test;
void require(bool ok, const char *msg) {
    if (!ok) {
        std::cerr << msg << "\n";
        std::exit(1);
    }
}
struct Fixture {
    Script s;
    Mailbox<Event> events;
    std::unique_ptr<Transport> t = makeTransport([this](Post) { return std::make_unique<FakeDriver>(s); });
    Transfer begin(Request r) {
        return t->start(std::move(r), [this](Transfer, Event e) { events.put(std::move(e)); });
    }
    void invalid(Request r) {
        begin(std::move(r));
        require(events.get().stage == Stage::Failed, "invalid request rejected");
        require(events.get().stage == Stage::Released, "invalid request released");
    }
};
void callbackErrors(std::string scenario) {
    Fixture f;
    if (scenario == "empty_sink") {
        require(f.t->start(Download{"https://invalid.example/unused"}, {}) == 0,
                "missing sink must synchronously reject transfer before opening a handle");
    }
    auto other = f.begin(Download{"https://example.com/unrelated"});
    require(f.s.opened.get().path == L"/unrelated", "empty sink opened a native channel");
    auto ongoing = f.s.pending.get();
    if (scenario == "throw_admit") {
        for (bool afterStart : {false, true}) {
            f.begin(RealtimeRequest{"token", [afterStart](Lane, const Task &start) -> bool {
                                        if (afterStart)
                                            start();
                                        throw 42;
                                    }});
            f.s.opened.get();
            auto error = f.events.get();
            require(error.stage == Stage::Failed && error.error == 574, "admission exception reported");
            if (afterStart)
                f.s.pending.get().finish({});
            f.s.closed.get()();
            require(f.events.get().stage == Stage::Released, "admission failure releases child");
        }
    }
    if (scenario == "throw_sink") {
        for (bool failFirst : {false, true}) {
            bool threw = false;
            f.t->start(Download{"https://example.com/throws"}, [&](Transfer id, Event e) {
                if (e.stage == Stage::Released) {
                    require(threw, "final notification follows observer error");
                    f.t->headers(id);
                    f.t->cancel(id);
                    f.events.put(std::move(e));
                    throw 42;
                }
                require(e.stage == (failFirst ? Stage::Failed : Stage::Sent), "expected notification");
                threw = true;
                throw std::runtime_error("observer threw");
            });
            f.s.opened.get();
            f.s.pending.get().finish({failFirst ? 12030u : 0u});
            f.s.closed.get()();
            require(f.events.get().stage == Stage::Released, "retire child after throwing observer");
        }
    }
    ongoing.finish({});
    require(f.events.get().stage == Stage::Sent, "unrelated transfer survived callback exception");
    f.t->headers(other);
    f.s.pending.get().finish({});
    require(f.events.get().status == 200, "unrelated transfer still completes");
    f.t->cancel(other);
    f.s.closed.get()();
    f.events.get();
}
void policy() {
    Fixture f;
    Admit gate = [](Lane, const Task &start) {
        start();
        return true;
    };
    f.invalid(FileRequest{"a\r\nX-secret: y", "boundary", 1, gate});
    f.invalid(RealtimeRequest{"", gate});
    f.invalid(FileRequest{"secret", "a\r\nb", 1, gate});
    f.invalid(Download{"http://example.com/"});
    f.invalid(Download{"https://secret@example.com/file"});
    auto id = f.begin(Download{"https://huggingface.co/a"});
    f.s.opened.get();
    f.s.pending.get().finish({});
    f.events.get();
    f.t->headers(id);
    auto h = f.s.pending.get();
    for (unsigned i = 0; i < 5; ++i) {
        f.s.response = {302, {}, "https://cdn.example.com/file?sig=x"};
        h.finish({});
        f.s.closed.get()();
        auto target = f.s.opened.get();
        require(target.host == L"cdn.example.com" && target.path == L"/file?sig=x" && target.headers.empty(),
                "validate every redirect and strip auth");
        f.s.pending.get().finish({});
        h = f.s.pending.get();
        require(h.op->kind == Kind::Headers, "follow redirect internally");
    }
    h.finish({});
    require(f.events.get().stage == Stage::Failed, "sixth redirect fails");
    f.s.closed.get()();
    f.events.get();
    id = f.begin(FileRequest{"key", "boundary", 1, gate});
    f.s.opened.get();
    f.s.pending.get().finish({});
    f.events.get();
    f.t->headers(id);
    f.s.pending.get().finish({});
    require(f.events.get().status == 302, "authenticated redirects returned directly");
    f.t->cancel(id);
    f.s.closed.get()();
    f.events.get();
}
void collisions() {
    for (auto websocket : {false, true}) {
        Fixture f;
        Admit permit = [](Lane, const Task &actual) {
            actual();
            return true;
        };
        Request r = FileRequest{"token", "bound", 3, permit};
        if (websocket)
            r = RealtimeRequest{"token", permit};
        auto id = f.begin(std::move(r));
        f.s.opened.get();
        f.s.pending.get().finish({});
        f.events.get();
        if (websocket) {
            f.t->headers(id);
            auto h = f.s.pending.get();
            f.s.response = {101};
            h.finish({});
            f.events.get();
        }
        auto body = std::make_shared<Bytes>(3, 'a');
        f.t->write(id, body);
        auto pending = f.s.pending.get();
        require(pending.op->kind == (websocket ? Kind::WsWrite : Kind::Write), "actual upload initiated");
        if (websocket)
            f.t->write(id, body);
        else
            f.t->headers(id);
        require(f.events.get().stage == Stage::Failed, "colliding commands fail once");
        auto release = f.s.closed.get();
        pending.finish({0, 3});
        pending = {};
        release();
        require(f.events.get().stage == Stage::Released, "late write cannot resume HTTP or WS");
    }
}
void duplex() {
    Fixture f;
    Mailbox<Lane> gates;
    auto id = f.begin(RealtimeRequest{"key", [&](Lane l, const Task &start) {
                                          gates.put(l);
                                          start();
                                          return true;
                                      }});
    auto target = f.s.opened.get();
    require(target.upgrade && target.path == L"/v1/realtime?intent=transcription", "fixed upgrade");
    require(gates.get() == Lane::Preparation, "handshake uses prepare permission");
    f.s.pending.get().finish({});
    f.events.get();
    f.t->headers(id);
    auto h = f.s.pending.get();
    f.s.response = {101};
    h.finish({});
    require(f.events.get().stage == Stage::Upgraded, "101 upgraded");
    f.t->read(id);
    auto read = f.s.pending.get();
    auto data = std::make_shared<const Bytes>(4, 'a');
    std::weak_ptr<const Bytes> buffer = data;
    f.t->write(id, data);
    data.reset();
    require(gates.get() == Lane::Audio, "audio uses audio permission");
    auto write = f.s.pending.get();
    require(read.op->kind == Kind::WsRead && write.op->kind == Kind::WsWrite,
            "concurrent separate directions");
    read.op->incoming.front() = 'b';
    read.finish({0, 1, Frame::TextFragment});
    auto result = f.events.get();
    require(result.frame == Frame::TextFragment && result.data == Bytes{'b'}, "read finishes ahead of write");
    f.t->read(id);
    auto read2 = f.s.pending.get();
    std::weak_ptr<Operation> pendingWrite = write.op, pendingRead = read2.op;
    // Native side delays both callbacks across explicit cancel, including fake final close.
    f.t->cancel(id);
    auto closed = f.s.closed.get();
    write.finish({0, 4});
    read2.finish({995});
    require(!buffer.expired(), "cancel keeps in-flight buffer alive");
    write = {};
    read2 = {};
    // A separate exchange fences the queued late callbacks on the executor.
    // The old exchange still owns both operations until its fake OS final.
    f.invalid(Download{"http://fixture.invalid/fence"});
    require(!buffer.expired() && !pendingWrite.expired() && !pendingRead.expired(),
            "both operations survive late callbacks before final close");
    closed();
    require(f.events.get().stage == Stage::Released && buffer.expired() && pendingWrite.expired() &&
                pendingRead.expired(),
            "read and write operations released after final close");
}
int main(int argc, char **argv) try {
    if (argc == 2 && (std::string(argv[1]) == "empty_sink" || std::string(argv[1]) == "throw_admit" ||
                      std::string(argv[1]) == "throw_sink")) {
        callbackErrors(argv[1]);
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "policy") {
        policy();
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "collisions") {
        collisions();
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "duplex") {
        duplex();
        return 0;
    }
    Script s;
    auto t = makeTransport([&](Post) { return std::make_unique<FakeDriver>(s); });
    require(bool(t), "shared async transport required");
    Mailbox<Event> cloud, model;
    auto canSend = std::make_shared<std::atomic_bool>(true);
    Admit gate = [canSend](Lane, const Task &start) {
        if (!*canSend)
            return false;
        start();
        return true;
    };
    auto id = t->start(FileRequest{"key", "boundary", 4, gate},
                       [&](Transfer, Event e) { cloud.put(std::move(e)); });
    auto target = s.opened.get();
    require(target.host == L"api.openai.com" && target.path == L"/v1/audio/transcriptions" &&
                target.headers.find(L"Bearer key") != std::wstring::npos,
            "fixed authenticated target");
    auto send = s.pending.get();
    auto dl =
        t->start(Download{"https://huggingface.co/a"}, [&](Transfer, Event e) { model.put(std::move(e)); });
    require(s.opened.get().headers.empty(), "download has no auth");
    auto other = s.pending.get();
    send.finish({});
    other.finish({});
    require(cloud.get().stage == Stage::Sent && model.get().stage == Stage::Sent, "two independent sends");
    *canSend = false;
    t->write(id, std::make_shared<Bytes>(4));
    require(cloud.get().stage == Stage::Failed, "revocation before new audio write");
    auto release = s.closed.get();
    t->headers(dl);
    auto headers = s.pending.get();
    require(headers.op->kind == Kind::Headers, "revoked audio must never reach driver");
    headers.finish({});
    require(model.get().status == 200, "download continues");
    release();
    require(cloud.get().stage == Stage::Released, "release after final close");
    t->read(dl);
    auto read = s.pending.get();
    require(read.op->incoming.size() == 65536, "bounded streaming download");
    read.op->incoming[0] = 9;
    read.finish({0, 1});
    require(model.get().data == Bytes{9}, "consume one chunk");
    t->cancel(dl);
    s.closed.get()();
    require(model.get().stage == Stage::Released, "independent release");
    s.immediate = 12030;
    s.early = true;
    id = t->start(RealtimeRequest{"key", gate}, [&](Transfer, Event e) { cloud.put(std::move(e)); });
    // Preparation admission is also checked at the actual send.
    require(cloud.get().stage == Stage::Failed, "revoked handshake");
    s.opened.get();
    s.closed.get()();
    cloud.get();
    *canSend = true;
    id = t->start(RealtimeRequest{"key", gate}, [&](Transfer, Event e) { cloud.put(std::move(e)); });
    s.opened.get();
    auto late = s.pending.get();
    require(cloud.get().error == 12030, "immediate error wins queued callback");
    late.finish({});
    s.closed.get()();
    require(cloud.get().stage == Stage::Released, "late callback cannot settle twice");
    s.immediate = 0;
    s.early = false;
    std::promise<void> observing, resume;
    auto wait = resume.get_future();
    auto blockSink = [&](Transfer, Event e) {
        if (e.stage == Stage::Sent) {
            observing.set_value();
            wait.wait();
        }
        cloud.put(std::move(e));
    };
    id = t->start(FileRequest{"key", "bound", 1, gate}, blockSink);
    s.opened.get();
    s.pending.get().finish({});
    observing.get_future().wait();
    t->write(id, std::make_shared<Bytes>(1));
    t->cancel(id);
    resume.set_value();
    cloud.get();
    s.closed.get()();
    cloud.get();
    dl = t->start(Download{"https://huggingface.co/a"}, [&](Transfer, Event e) { model.put(std::move(e)); });
    s.opened.get();
    auto next = s.pending.get();
    if (next.op->kind != Kind::Send) {
        std::cerr << "queued write overtook notified cancellation\n";
        std::exit(1);
    }
    next.finish({});
    model.get();
    t->cancel(dl);
    s.closed.get()();
    model.get();
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
