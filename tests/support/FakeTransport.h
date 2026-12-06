#pragma once
#include "net/TransportDriver.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <stdexcept>
namespace myasr::test {
using namespace net;
using namespace net::detail;
template <class T> class Mailbox {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<T> items;

public:
    void put(T v) {
        std::lock_guard lock(mutex);
        items.push_back(std::move(v));
        changed.notify_one();
    }
    T get() {
        std::unique_lock lock(mutex);
        if (!changed.wait_for(lock, std::chrono::seconds(4), [&] { return !items.empty(); }))
            throw std::runtime_error("expected transport event timed out");
        auto value = std::move(items.front());
        items.pop_front();
        return value;
    }
};
struct Pending {
    std::shared_ptr<Operation> op;
    Finish finish;
};
struct Script {
    Mailbox<Target> opened;
    Mailbox<Pending> pending;
    Mailbox<Task> closed;
    Response response{200};
    std::atomic_uint immediate{};
    std::atomic_bool early{};
};
class FakeChannel final : public Channel {
    Script &script;

public:
    explicit FakeChannel(Script &s) : script(s) {}
    std::uint32_t initiate(std::shared_ptr<Operation> op, Finish done) override {
        if (script.early)
            done({});
        script.pending.put({std::move(op), std::move(done)});
        return script.immediate;
    }
    std::uint32_t response(Response &value) override {
        value = script.response;
        return 0;
    }
    std::uint32_t upgrade() override { return 0; }
    void close(Task done) override { script.closed.put(std::move(done)); }
};
class FakeDriver final : public Driver {
    Script &script;

public:
    explicit FakeDriver(Script &s) : script(s) {}
    std::unique_ptr<Channel> open(const Target &t, std::uint32_t &) override {
        script.opened.put(t);
        return std::make_unique<FakeChannel>(script);
    }
};
} // namespace myasr::test
