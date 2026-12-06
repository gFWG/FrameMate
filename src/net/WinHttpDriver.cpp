#include "net/TransportDriver.h"
#include <Windows.h>
#include <winhttp.h>
#include <array>
#include <utility>

namespace myasr::net::detail {
#ifdef MYASR_TEST_LOOPBACK_ONLY
void observeNativeContext(bool socket, std::weak_ptr<void> context);
void observeFinalHandle(bool socket);
#endif
namespace {
struct Handle {
    HINTERNET value{};
    void close() {
        if (value)
            WinHttpCloseHandle(std::exchange(value, nullptr));
    }
    ~Handle() { close(); }
    Handle() = default;
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
};

// Last reference is dropped after the OS final notification and every task
// copied from a native callback. The connection is then closed on the executor.
struct Retirement {
    Task released;
    ~Retirement() {
        if (released)
            released();
    }
};
struct Registered {
    std::shared_ptr<Operation> op;
    Finish done;
};
struct Context : std::enable_shared_from_this<Context> {
    Context(Post p, std::shared_ptr<Retirement> r, bool ws)
        : post(std::move(p)), retirement(std::move(r)), socket(ws) {}
    Post post;
    std::shared_ptr<Retirement> retirement;
    bool socket;
    std::shared_ptr<Context> osReference;
    std::mutex mutex;
    std::array<std::shared_ptr<Registered>, 2> slots;
    auto &slot(Kind k) { return slots[k == Kind::WsWrite ? 1 : 0]; }
};
std::optional<Kind> errorKind(const WINHTTP_ASYNC_RESULT &error) {
    switch (error.dwResult) {
    case API_SEND_REQUEST:
        return Kind::Send;
    case API_WRITE_DATA:
        return Kind::Write;
    case API_RECEIVE_RESPONSE:
        return Kind::Headers;
    case API_READ_DATA:
        return Kind::Read;
    default:
        return {};
    }
}
Frame frameType(WINHTTP_WEB_SOCKET_BUFFER_TYPE type) {
    switch (type) {
    case WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE:
        return Frame::Text;
    case WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE:
        return Frame::TextFragment;
    case WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE:
        return Frame::BinaryFragment;
    case WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE:
        return Frame::Close;
    default:
        return Frame::Binary;
    }
}
void CALLBACK statusCallback(HINTERNET, DWORD_PTR raw, DWORD status, void *info, DWORD size) {
    if (!raw)
        return;
    auto ctx = reinterpret_cast<Context *>(raw)->shared_from_this();
    if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
        ctx->post([ctx] {
            ctx->osReference.reset();
#ifdef MYASR_TEST_LOOPBACK_ONLY
            observeFinalHandle(ctx->socket);
#endif
        });
        return;
    }
    std::optional<Kind> kind;
    Completion c;
    switch (status) {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        kind = Kind::Send;
        break;
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        kind = Kind::Headers;
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE: {
        const bool read = status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE;
        if (ctx->socket) {
            kind = read ? Kind::WsRead : Kind::WsWrite;
            if (size != sizeof(WINHTTP_WEB_SOCKET_STATUS) || !info) {
                c.error = ERROR_INVALID_DATA;
                break;
            }
            auto &data = *static_cast<WINHTTP_WEB_SOCKET_STATUS *>(info);
            c.count = data.dwBytesTransferred;
            c.frame = frameType(data.eBufferType);
        } else {
            kind = read ? Kind::Read : Kind::Write;
            if (read)
                c.count = size;
            else if (info && size == sizeof(DWORD))
                c.count = *static_cast<DWORD *>(info);
            else
                c.error = ERROR_INVALID_DATA;
        }
        break;
    }
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        if (ctx->socket && info && size == sizeof(WINHTTP_WEB_SOCKET_ASYNC_RESULT)) {
            auto &result = *static_cast<WINHTTP_WEB_SOCKET_ASYNC_RESULT *>(info);
            c.error = result.AsyncResult.dwError;
            if (result.Operation == WINHTTP_WEB_SOCKET_SEND_OPERATION)
                kind = Kind::WsWrite;
            if (result.Operation == WINHTTP_WEB_SOCKET_RECEIVE_OPERATION)
                kind = Kind::WsRead;
        } else if (!ctx->socket && info && size == sizeof(WINHTTP_ASYNC_RESULT)) {
            auto &result = *static_cast<WINHTTP_ASYNC_RESULT *>(info);
            c.error = result.dwError;
            kind = errorKind(result);
        }
        break;
    default:
        return;
    }
    if (!kind)
        return;
    std::shared_ptr<Registered> entry;
    {
        std::lock_guard lock(ctx->mutex);
        auto &slot = ctx->slot(*kind);
        if (slot && slot->op->kind == kind)
            entry = std::exchange(slot, {});
    }
    if (entry)
        ctx->post([ctx, entry, c] { entry->done(c); });
}
constexpr DWORD notifications = WINHTTP_CALLBACK_FLAG_HANDLES | WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE |
                                WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE |
                                WINHTTP_CALLBACK_FLAG_READ_COMPLETE | WINHTTP_CALLBACK_FLAG_WRITE_COMPLETE |
                                WINHTTP_CALLBACK_FLAG_REQUEST_ERROR;

DWORD header(HINTERNET h, DWORD which, std::string &out) {
    DWORD bytes{};
    if (!WinHttpQueryHeaders(h, which, nullptr, nullptr, &bytes, nullptr)) {
        auto e = GetLastError();
        if (e == ERROR_WINHTTP_HEADER_NOT_FOUND)
            return 0;
        if (e != ERROR_INSUFFICIENT_BUFFER)
            return e;
    }
    if (!bytes)
        return 0;
    if (bytes > 65536)
        return ERROR_INVALID_DATA;
    std::wstring value(bytes / sizeof(wchar_t), 0);
    if (!WinHttpQueryHeaders(h, which, nullptr, value.data(), &bytes, nullptr))
        return GetLastError();
    value.resize(bytes / sizeof(wchar_t));
    for (wchar_t ch : value) {
        if (ch < 32 || ch > 126)
            return ERROR_INVALID_DATA;
        out.push_back(static_cast<char>(ch));
    }
    return 0;
}
class NativeChannel final : public Channel {
    Handle connection, request, socket;
    Post post;
    std::shared_ptr<Retirement> retirement = std::make_shared<Retirement>();
    std::shared_ptr<Context> http, ws;
    DWORD length{};

public:
    explicit NativeChannel(Post p) : post(std::move(p)) {}
    DWORD setup(HINTERNET session, const Target &target) {
        length = target.length;
        connection.value = WinHttpConnect(session, target.host.c_str(), target.port, 0);
        if (!connection.value)
            return GetLastError();
#ifdef MYASR_TEST_LOOPBACK_ONLY
        constexpr DWORD flags = 0;
#else
        constexpr DWORD flags = WINHTTP_FLAG_SECURE;
#endif
        request.value =
            WinHttpOpenRequest(connection.value, target.post ? L"POST" : L"GET", target.path.c_str(), nullptr,
                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!request.value)
            return GetLastError();
        http = std::make_shared<Context>(post, retirement, false);
#ifdef MYASR_TEST_LOOPBACK_ONLY
        observeNativeContext(false, http);
#endif
        auto ptr = reinterpret_cast<DWORD_PTR>(http.get());
        if (!WinHttpSetOption(request.value, WINHTTP_OPTION_CONTEXT_VALUE, &ptr, sizeof(ptr)))
            return GetLastError();
        if (WinHttpSetStatusCallback(request.value, statusCallback, notifications, 0) ==
            WINHTTP_INVALID_STATUS_CALLBACK)
            return GetLastError();
        http->osReference = http;
        DWORD disable = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        if (!WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable)))
            return GetLastError();
        if (target.upgrade &&
            !WinHttpSetOption(request.value, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0))
            return GetLastError();
        if (!target.headers.empty() &&
            !WinHttpAddRequestHeaders(request.value, target.headers.c_str(), DWORD(target.headers.size()),
                                      WINHTTP_ADDREQ_FLAG_ADD))
            return GetLastError();
        return 0;
    }
    std::uint32_t initiate(std::shared_ptr<Operation> op, Finish done) override {
        auto ctx = socket.value ? ws : http;
        auto h = socket.value ? socket.value : request.value;
        {
            std::lock_guard lock(ctx->mutex);
            ctx->slot(op->kind) = std::make_shared<Registered>(Registered{op, std::move(done)});
        }
        BOOL ok{};
        switch (op->kind) {
        case Kind::Send:
            ok = WinHttpSendRequest(h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, length,
                                    reinterpret_cast<DWORD_PTR>(ctx.get()));
            break;
        case Kind::Headers:
            ok = WinHttpReceiveResponse(h, nullptr);
            break;
        case Kind::Write:
            ok = WinHttpWriteData(h, op->outgoing->data(), DWORD(op->outgoing->size()), nullptr);
            break;
        case Kind::Read:
            ok = WinHttpReadData(h, op->incoming.data(), DWORD(op->incoming.size()), nullptr);
            break;
        case Kind::WsWrite:
            return WinHttpWebSocketSend(h, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                        const_cast<std::uint8_t *>(op->outgoing->data()),
                                        DWORD(op->outgoing->size()));
        case Kind::WsRead:
            return WinHttpWebSocketReceive(h, op->incoming.data(), DWORD(op->incoming.size()), nullptr,
                                           nullptr);
        }
        return ok ? ERROR_SUCCESS : GetLastError();
    }
    std::uint32_t response(Response &r) override {
        DWORD status{}, size = sizeof(status);
        if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 nullptr, &status, &size, nullptr))
            return GetLastError();
        r.status = status;
        if (auto e = header(request.value, WINHTTP_QUERY_RETRY_AFTER, r.retryAfter))
            return e;
        return header(request.value, WINHTTP_QUERY_LOCATION, r.location);
    }
    std::uint32_t upgrade() override {
        ws = std::make_shared<Context>(post, retirement, true);
#ifdef MYASR_TEST_LOOPBACK_ONLY
        observeNativeContext(true, ws);
#endif
        socket.value = WinHttpWebSocketCompleteUpgrade(request.value, reinterpret_cast<DWORD_PTR>(ws.get()));
        if (!socket.value)
            return GetLastError();
        ws->osReference = ws;
        request.close();
        http.reset();
        return 0;
    }
    void close(Task released) override {
        retirement->released = std::move(released);
        socket.close();
        request.close();
        ws.reset();
        http.reset();
        retirement.reset();
        // Channel is destroyed by the queued release, closing its connection.
    }
};
class NativeDriver final : public Driver {
    Post post;
    Handle session;
    DWORD initError{};
#ifdef MYASR_TEST_LOOPBACK_ONLY
    std::uint16_t port;

public:
    NativeDriver(Post p, std::uint16_t loopback) : post(std::move(p)), port(loopback) {
        constexpr auto proxy = WINHTTP_ACCESS_TYPE_NO_PROXY;
#else
public:
    explicit NativeDriver(Post p) : post(std::move(p)) {
        constexpr auto proxy = WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
#endif
        session.value = WinHttpOpen(L"MyASR/1", proxy, nullptr, nullptr, WINHTTP_FLAG_ASYNC);
        if (!session.value)
            initError = GetLastError();
    }
    std::unique_ptr<Channel> open(const Target &target, std::uint32_t &error) override {
        if (initError) {
            error = initError;
            return {};
        }
        auto channel = std::make_unique<NativeChannel>(post);
#ifdef MYASR_TEST_LOOPBACK_ONLY
        Target fixture = target;
        fixture.host = L"127.0.0.1";
        fixture.port = port;
        fixture.headers.clear();
        error = channel->setup(session.value, fixture);
#else
        error = channel->setup(session.value, target);
#endif
        return channel;
    }
};
} // namespace
#ifdef MYASR_TEST_LOOPBACK_ONLY
std::unique_ptr<Driver> loopbackDriver(Post p, std::uint16_t port) {
    return std::make_unique<NativeDriver>(std::move(p), port);
}
#else
static std::unique_ptr<Driver> nativeDriver(Post p) { return std::make_unique<NativeDriver>(std::move(p)); }
#endif
} // namespace myasr::net::detail
#ifndef MYASR_TEST_LOOPBACK_ONLY
namespace myasr::net {
std::unique_ptr<Transport> makeWinHttpTransport() { return detail::makeTransport(detail::nativeDriver); }
} // namespace myasr::net
#endif
