#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace myasr::core {

struct RunKey {
    std::uint64_t session{};
    std::uint64_t generation{};
    auto operator<=>(const RunKey&) const = default;
};

struct TurnKey {
    RunKey run;
    std::uint64_t seq{};
    auto operator<=>(const TurnKey&) const = default;
};

using EndpointEpoch = std::uint64_t;

struct SourceTime {
    std::int64_t qpc100ns{};
    bool estimated{};
    bool operator==(const SourceTime&) const = default;
};

struct SourcePosition {
    EndpointEpoch epoch{};
    std::uint32_t sampleRate{};
    std::uint64_t frame{};
    std::optional<SourceTime> time{};
    bool operator==(const SourcePosition&) const = default;
};

struct SourceSpan {
    EndpointEpoch epoch{};
    std::uint32_t sampleRate{};
    std::uint64_t beginFrame{};
    std::uint64_t endFrame{};
    std::optional<SourceTime> beginTime{};
    std::optional<SourceTime> endTime{};
    bool operator==(const SourceSpan&) const = default;
};

struct HistoryId {
    std::uint64_t value{};
    auto operator<=>(const HistoryId&) const = default;
};

struct DictVersion {
    std::uint64_t value{};
    auto operator<=>(const DictVersion&) const = default;
};

bool validCaptionUtf8(std::string_view text);
inline constexpr std::size_t maxCaptionTextBytes = 64 * 1024;
inline constexpr std::size_t maxPendingCaptionTurns = 64;

enum class GapReason {
    Timeout,
    Cancelled,
    QueueDropped,
    RecognitionFailed,
    ResultUnknown,
    FileSize,
    InputDiscontinuity,
    TextLimit,
    InvalidText,
    ProtocolViolation,
    CapacityExceeded,
};

struct Open {
    TurnKey turn;
    SourcePosition sourceBegin;
    std::string language;
    bool operator==(const Open&) const = default;
};

struct Draft {
    TurnKey turn;
    std::uint64_t revision{};
    std::string completeUtf8;
};

struct Final {
    TurnKey turn;
    SourceSpan sourceSpan;
    std::string authoritativeUtf8;
    bool operator==(const Final&) const = default;
};

struct FileSizeIssue {
    std::uint64_t wavBytes;
    bool serverRejected;
    bool operator==(const FileSizeIssue&) const = default;
};

struct Gap {
    TurnKey turn;
    std::optional<SourceSpan> sourceSpan;
    GapReason reason;
    std::optional<FileSizeIssue> fileSize{};
};

struct StreamGap {
    RunKey run;
    std::optional<SourceSpan> sourceSpan;
    GapReason reason;
};

struct WordSpan {
    std::uint32_t begin16{};
    std::uint32_t end16{};
    std::uint64_t entryId{};
    bool operator==(const WordSpan&) const = default;
};

struct Annotated {
    HistoryId historyId;
    DictVersion version;
    std::vector<WordSpan> spans;
};

using CaptionEvent = std::variant<Open, Draft, Final, Gap, StreamGap, Annotated>;

}  // namespace myasr::core
