#pragma once

#include "core/HistoryStore.h"

#include <deque>

namespace myasr::core {

enum class CaptionStatus { Accepted, Ignored, ProtocolError, Overflow, StreamInterrupted };

struct CaptionResult {
    CaptionStatus status = CaptionStatus::Ignored;
    std::optional<GapReason> gapReason{};
    std::vector<HistoryId> annotationCandidates{};
    std::optional<FileSizeIssue> fileSize{};
    std::optional<SourceSpan> sourceSpan{};
};

struct CaptionLine {
    TurnKey turn;
    std::optional<HistoryId> historyId;
    std::string text;
    bool draft{};
    std::optional<Annotation> annotation;
    std::optional<SourceSpan> source{};
    uint64_t revision{};
    bool operator==(const CaptionLine&) const = default;
};

struct CaptionSnapshot {
    std::optional<CaptionLine> main;
    std::optional<CaptionLine> preview;
    std::optional<HistoryId> selected;
    bool canPrevious{};
    bool canNext{};
    bool canReturnToLive{};
    bool processing{};
};

// The controller owns the run lifecycle and calls all caption operations on one thread.
class CaptionReducer {
public:
    explicit CaptionReducer(HistoryStore& history) : history_(history) {}

    void beginRun(RunKey run);
    CaptionResult accept(CaptionEvent event);
    // Complete unresolved turns as gaps and release any finals already received.
    CaptionResult settleRun(RunKey run);
    // Discard all transient state for this run, leaving history and selection intact.
    void retireRun(RunKey run);
    CaptionSnapshot snapshot() const;

private:
    struct OpenText {
        std::optional<std::uint64_t> revision{};
        std::optional<std::string> draft{};
        bool frozen{};
    };

    struct FinalText {
        Final event;
        bool visible;
    };

    // A rejected Final settles as a gap without keeping its invalid text.
    struct RejectedFinal {};

    struct Row {
        Open registration;
        std::variant<OpenText, FinalText, Gap, RejectedFinal> state{OpenText{}};
    };

    struct RunState {
        explicit RunState(RunKey run) : key(run) {}

        std::optional<std::size_t> rowIndex(std::uint64_t seq) const;

        RunKey key;
        std::deque<Row> rows;
        std::optional<SourcePosition> lastSourceBegin;
        std::uint64_t lastOpened{};
        // Remember the newest displayed turn even after it loses its text.
        std::uint64_t displayed{};
        bool accepting = true;
    };

    CaptionResult handle(Open event);
    CaptionResult handle(Draft event);
    CaptionResult handle(Final event);
    CaptionResult handle(Gap event);
    CaptionResult handle(StreamGap event);
    CaptionResult failRun(CaptionStatus status, GapReason reason);
    CaptionResult release(std::optional<GapReason> reason = {}, std::optional<SourceSpan> source = {});
    std::optional<CaptionLine> liveLine() const;

    HistoryStore& history_;
    std::optional<RunState> run_;
};

}  // namespace myasr::core
