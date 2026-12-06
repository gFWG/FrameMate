#pragma once
#include "core/ResultInbox.h"
#include <memory>

namespace myasr::net {
using Transfer = std::uint64_t;
using Bytes = std::vector<std::uint8_t>;
using Buffer = std::shared_ptr<const Bytes>;
enum class Lane { Preparation, Audio };
using Admit = std::function<bool(Lane, const std::function<void()> &)>;
bool validToken(std::string_view);
Admit admission(core::ResultInbox &, core::RunKey);

struct FileRequest {
    std::string bearer, boundary;
    std::uint32_t bodyBytes;
    Admit admit;
};
struct RealtimeRequest {
    std::string bearer;
    Admit admit;
};
struct Download {
    std::string httpsUrl;
};
using Request = std::variant<FileRequest, RealtimeRequest, Download>;
enum class Stage { Sent, Written, Headers, Upgraded, Data, Failed, Released };
enum class Frame { Http, Text, TextFragment, Binary, BinaryFragment, Close };
struct Event {
    Stage stage{};
    std::uint32_t error{}, status{}, count{};
    std::string retryAfter;
    Bytes data;
    Frame frame{Frame::Http};
};
using Sink = std::function<void(Transfer, Event)>;

// start returns 0 immediately for an empty Sink, before any I/O. An exception
// from Admit reports Failed (ERROR_UNHANDLED_EXCEPTION). An exception from Sink
// retires that transfer. Released is attempted once after cleanup, even if an
// earlier delivery threw. Exceptions during Released are contained.
// All accepted calls enqueue work. One HTTP command, or one read and one write on an
// upgraded socket, may be outstanding. Observers run on the serial executor.
// After Sent, issue writes (file) then headers(). After Headers/Upgraded, pull
// reads explicitly for backpressure. Cancel after EOF or when finished.
class Transport {
public:
    virtual ~Transport() = default;
    // The composition calls this after all producer threads and children return.
    // Called off the GUI thread. Implementations join their idle executor here.
    virtual void shutdown() {}
    virtual Transfer start(Request, Sink) = 0;
    virtual void write(Transfer, Buffer, Lane = Lane::Audio) = 0;
    virtual void headers(Transfer) = 0;
    virtual void read(Transfer) = 0;
    virtual void cancel(Transfer) = 0;
};
std::unique_ptr<Transport> makeWinHttpTransport();
} // namespace myasr::net
