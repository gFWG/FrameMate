#pragma once
#include "net/WinHttpTransport.h"

namespace myasr::net::detail {
enum class Kind { Send, Write, Headers, Read, WsWrite, WsRead };
struct Operation {
    Kind kind;
    Buffer outgoing;
    Bytes incoming;
};
struct Completion {
    std::uint32_t error{}, count{};
    Frame frame{Frame::Http};
};
struct Target {
    std::wstring host, path, headers;
    std::uint32_t length{};
    bool post{}, upgrade{};
    std::uint16_t port{443};
};
struct Response {
    std::uint32_t status{};
    std::string retryAfter, location;
};
using Finish = std::function<void(Completion)>;
using Task = std::function<void()>;
class Channel {
public:
    virtual ~Channel() = default;
    virtual std::uint32_t initiate(std::shared_ptr<Operation>, Finish) = 0;
    virtual std::uint32_t response(Response &) = 0;
    virtual std::uint32_t upgrade() = 0;
    virtual void close(Task released) = 0;
};
class Driver {
public:
    virtual ~Driver() = default;
    virtual std::unique_ptr<Channel> open(const Target &, std::uint32_t &error) = 0;
};
using Post = std::function<void(Task)>;
using Factory = std::function<std::unique_ptr<Driver>(Post)>;
std::unique_ptr<Transport> makeTransport(Factory);
} // namespace myasr::net::detail
