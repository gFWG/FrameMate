#include "core/CaptionReducer.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace myasr::core;
constexpr RunKey firstRun{1, 1};
constexpr RunKey secondRun{2, 2};
constexpr std::uint64_t firstFrame = 1ULL << 34;

void check(bool condition, std::string_view message)
{
    if (!condition) {
        throw std::runtime_error(std::string(message));
    }
}

Open open(RunKey run, std::uint64_t seq, std::string language = "ja")
{
    return {{run, seq}, {7, 48000, firstFrame + seq * 100}, std::move(language)};
}

Final final(RunKey run, std::uint64_t seq, std::string text)
{
    const auto start = open(run, seq).sourceBegin;
    return {{run, seq}, {start.epoch, start.sampleRate, start.frame, start.frame + 100},
            std::move(text)};
}

struct Replay {
    HistoryStore history;
    CaptionReducer captions{history};

    Replay() { captions.beginRun(firstRun); }

    void openTurn(std::uint64_t seq, RunKey run = firstRun)
    {
        check(captions.accept(open(run, seq)).status == CaptionStatus::Accepted,
              "a contiguous Open must register");
    }

    CaptionResult finish(std::uint64_t seq, std::string text, RunKey run = firstRun)
    {
        return captions.accept(final(run, seq, std::move(text)));
    }

    void add(std::uint64_t seq, std::string text)
    {
        openTurn(seq);
        check(finish(seq, std::move(text)).status == CaptionStatus::Accepted,
              "a valid Final must be accepted");
    }
};

void outOfOrderFinals()
{
    Replay replay;
    replay.openTurn(1);
    replay.openTurn(2);

    auto later = replay.finish(2, "はい");
    check(later.status == CaptionStatus::Accepted, "receive 2 while 1 is open");
    check(later.annotationCandidates.empty() && replay.history.entries().empty(),
          "final 2 must wait to enter history");
    const auto pending = replay.captions.snapshot();
    check(pending.main && pending.main->turn.seq == 2 && !pending.main->historyId
              && !pending.main->draft && pending.main->text == "はい",
          "pending final 2 is authoritative in the live slot");
    check(replay.captions.accept(Draft{{firstRun, 2}, 5, "late"}).status
              == CaptionStatus::Ignored,
          "an awaiting final cannot be overwritten by a draft");

    auto released = replay.finish(1, "はい");
    const auto& entries = replay.history.entries();
    check(entries.size() == 2 && entries[0].origin.seq == 1 && entries[1].origin.seq == 2,
          "equal final strings from separate turns must both enter history in source order");
    check(entries[0].id == HistoryId{1} && entries[1].id == HistoryId{2}
              && released.annotationCandidates == std::vector<HistoryId>{{1}, {2}},
          "issue ordered IDs and Japanese annotation candidates at release");
    const auto live = replay.captions.snapshot();
    check(live.main && live.main->historyId == HistoryId{2},
          "older final 1 cannot replace displayed turn 2");
    check(replay.finish(2, "はい").status == CaptionStatus::Ignored && entries.size() == 2,
          "the released watermark drops a replayed final");
}

void deferredEvictionRepairsSelection()
{
    Replay replay;
    check(!replay.history.setLimit(0) && !replay.history.setLimit(51) && replay.history.setLimit(5),
          "history accepts capacities in 1–50");
    replay.add(1, "A");
    replay.add(2, "B");
    replay.add(3, "C");
    replay.add(4, "D");
    replay.add(5, "E");
    for (int i = 0; i < 3; ++i) {
        check(replay.history.navigate(HistoryDirection::Previous), "navigate from E toward B");
    }
    check(replay.captions.snapshot().selected == HistoryId{2}, "B is selected by ID");

    check(replay.history.setLimit(2), "accept a reduced capacity");
    replay.captions.retireRun(firstRun);
    replay.captions.beginRun(secondRun);
    replay.openTurn(1, secondRun);
    replay.captions.accept(Draft{{secondRun, 1}, 1, "working"});
    auto view = replay.captions.snapshot();
    check(view.main && view.main->text == "B" && view.preview && view.preview->text == "working",
          "a new run and draft preserve B while the live preview updates");
    replay.finish(1, " \t\u3000\u0085\u202f\r\n", secondRun);
    view = replay.captions.snapshot();
    check(replay.history.entries().size() == 5 && view.main && view.main->text == "B"
              && view.preview && view.preview->text == "E",
          "Unicode whitespace ends the round and clears the draft without trimming history");

    replay.openTurn(2, secondRun);
    replay.finish(2, "F", secondRun);
    view = replay.captions.snapshot();
    const auto& entries = replay.history.entries();
    check(entries.size() == 2 && entries[0].originalUtf8 == "E" && entries[1].originalUtf8 == "F",
          "F applies the pending capacity and leaves E and F");
    check(view.selected == HistoryId{5} && view.main && view.main->text == "E"
              && view.preview && view.preview->text == "F" && !view.canPrevious && view.canNext,
          "eviction repairs the cursor, content and navigation in the same snapshot");
    check(replay.history.navigate(HistoryDirection::Next) && !replay.captions.snapshot().selected,
          "navigating forward to the latest finalized entry returns to Live");
}

void draftOrdering()
{
    Replay replay;
    replay.openTurn(1);
    replay.captions.accept(Draft{{firstRun, 1}, 1, "long earlier draft"});
    replay.captions.accept(Draft{{firstRun, 1}, 3, "short"});
    replay.captions.accept(Draft{{firstRun, 1}, 2, "old revision"});
    replay.openTurn(2);
    auto current = replay.captions.snapshot().main;
    check(current && current->draft && current->text == "short",
          "a newer revision replaces the full draft and an empty Open keeps it visible");
    replay.captions.accept(Draft{{firstRun, 2}, 1, "new turn"});
    replay.captions.accept(Draft{{firstRun, 1}, 4, "older turn"});
    current = replay.captions.snapshot().main;
    check(current && current->text == "new turn", "an earlier turn cannot take back the live slot");
    replay.captions.accept(Gap{{firstRun, 2}, std::nullopt, GapReason::Timeout});
    current = replay.captions.snapshot().main;
    check(!current, "a Gap removes its draft without reviving an earlier draft");
}

void limitsAndPunctuation()
{
    Replay replay;
    replay.openTurn(1);
    replay.openTurn(2);
    replay.captions.accept(Draft{{firstRun, 1}, 1, "visible"});
    replay.captions.accept(Draft{{firstRun, 1}, 2, std::string(65537, 'd')});
    replay.captions.accept(Draft{{firstRun, 1}, 3, "ignored draft"});
    const auto draft = replay.captions.snapshot().main;
    check(draft && draft->text == "visible", "an oversized draft freezes only that turn's draft");
    const auto oversized = replay.finish(2, std::string(65537, 'x'));
    check(oversized.status == CaptionStatus::Accepted && oversized.gapReason == GapReason::TextLimit,
          "an oversized final settles as a reported Gap");
    const Gap competingTimeout{{firstRun, 2}, final(firstRun, 2, "").sourceSpan, GapReason::Timeout};
    const auto lateTimeout = replay.captions.accept(competingTimeout);
    check(lateTimeout.status == CaptionStatus::Ignored && !lateTimeout.gapReason,
          "a timeout racing an oversized buffered Final does not fault the run or settle again");
    const auto legal = replay.finish(1, std::string(65536, 'x'));
    check(legal.status == CaptionStatus::Accepted && replay.history.entries().size() == 1
              && replay.history.entries().front().originalUtf8.size() == 65536,
          "a legal final can replace a frozen draft and a byte-limit-sized final enters history");
    replay.add(3, "　！？　");
    check(replay.history.entries().back().originalUtf8 == "　！？　",
          "preserve punctuation-only finals byte-for-byte including spaces");
}

void faultSettlesBeforeRetirement()
{
    Replay replay;
    replay.openTurn(1);
    replay.openTurn(2);
    replay.finish(2, "received");
    const auto interrupted = replay.captions.accept(
        StreamGap{firstRun, std::nullopt, GapReason::InputDiscontinuity});
    check(interrupted.status == CaptionStatus::StreamInterrupted
              && interrupted.gapReason == GapReason::InputDiscontinuity,
          "stream interruption reaches the controller even with unresolved turns");
    check(replay.finish(1, "too late").status == CaptionStatus::Ignored,
          "interruption closes result admission");
    replay.captions.settleRun(firstRun);
    replay.captions.retireRun(firstRun);
    replay.captions.beginRun(secondRun);
    replay.openTurn(1, secondRun);
    replay.captions.accept(Draft{{firstRun, 1}, 50, "old"});
    check(replay.finish(1, "old", firstRun).status == CaptionStatus::Ignored,
          "a retired generation cannot add captions to the current run");
    check(replay.history.entries().size() == 1
              && replay.history.entries().front().originalUtf8 == "received",
          "settling a failed run preserves already received valid finals");
}

void protocolFaultsStopAdmission()
{
    Replay replay;
    replay.openTurn(1);
    const auto repeated = replay.captions.accept(open(firstRun, 1));
    check(repeated.status == CaptionStatus::Ignored, "an identical registered Open is idempotent");
    const auto conflicting = replay.captions.accept(open(firstRun, 1, "en"));
    check(conflicting.status == CaptionStatus::ProtocolError,
          "a conflicting Open for the same registered number reports a protocol error");
    check(replay.finish(1, "untrusted").status == CaptionStatus::Ignored
              && replay.history.entries().empty(),
          "a protocol failure closes admission without synthesizing history");

    Replay skipped;
    check(skipped.captions.accept(open(firstRun, 2)).status == CaptionStatus::ProtocolError,
          "the first Open cannot skip sequence 1");

    Replay unopened;
    check(unopened.finish(1, "too soon").status == CaptionStatus::ProtocolError,
          "a Final cannot implicitly register a turn");

    Replay crossed;
    crossed.openTurn(1);
    auto spanMismatch = final(firstRun, 1, "corrupt");
    ++spanMismatch.sourceSpan.epoch;
    check(crossed.captions.accept(spanMismatch).status == CaptionStatus::ProtocolError,
          "a Final must match the original source epoch");

    Replay conflict;
    conflict.openTurn(1);
    conflict.openTurn(2);
    conflict.finish(2, "first result");
    check(conflict.finish(2, "first result").status == CaptionStatus::Ignored
              && conflict.finish(2, "conflict").status == CaptionStatus::ProtocolError,
          "buffered finals accept identical retries but reject conflicting authority");
}

void bufferedGapRejectsConflictingRetry()
{
    for (const bool changeEpoch : {false, true}) {
        Replay replay;
        replay.openTurn(1);
        replay.openTurn(2);
        const Gap timeout{{firstRun, 2}, final(firstRun, 2, "").sourceSpan, GapReason::Timeout};
        check(replay.captions.accept(timeout).status == CaptionStatus::Accepted,
              "Gap 2 waits for Open 1 to settle");
        check(replay.captions.accept(timeout).status == CaptionStatus::Ignored,
              "an exact retry of the buffered Gap is idempotent");

        auto conflict = timeout;
        if (changeEpoch) {
            ++conflict.sourceSpan->epoch;
        } else {
            ++conflict.sourceSpan->endFrame;
        }
        const auto result = replay.captions.accept(conflict);
        check(result.status == CaptionStatus::ProtocolError
                  && result.gapReason == GapReason::ProtocolViolation,
              changeEpoch ? "a buffered Gap retry crossing the source epoch must fault the run"
                          : "a buffered Gap retry with a changed end frame must fault the run");
        check(replay.finish(1, "late").status == CaptionStatus::Ignored
                  && replay.history.entries().empty(),
              "protocol conflict closes further result admission");
    }
}

void bufferedAlternateTerminalRejectsCrossEpoch()
{
    for (const bool finalFirst : {false, true}) {
        Replay replay;
        replay.openTurn(1);
        replay.openTurn(2);
        auto success = final(firstRun, 2, "received");
        Gap timeout{{firstRun, 2}, success.sourceSpan, GapReason::Timeout};
        CaptionResult rejected;
        if (finalFirst) {
            replay.captions.accept(success);
            ++timeout.sourceSpan->epoch;
            rejected = replay.captions.accept(timeout);
        } else {
            replay.captions.accept(timeout);
            ++success.sourceSpan.epoch;
            rejected = replay.captions.accept(success);
        }
        check(rejected.status == CaptionStatus::ProtocolError,
              finalFirst ? "reject a cross-epoch Gap even after a buffered Final"
                         : "reject a cross-epoch Final even after a buffered Gap");
    }
}

void timeoutAndSuccessKeepFirstTerminal()
{
    for (const bool finalFirst : {false, true}) {
        Replay replay;
        replay.openTurn(1);
        replay.openTurn(2);
        const auto success = final(firstRun, 2, "received");
        const Gap timeout{{firstRun, 2}, success.sourceSpan, GapReason::Timeout};
        const auto first = finalFirst ? replay.captions.accept(success) : replay.captions.accept(timeout);
        const auto second = finalFirst ? replay.captions.accept(timeout) : replay.captions.accept(success);
        check(first.status == CaptionStatus::Accepted && second.status == CaptionStatus::Ignored,
              "a valid timeout and success racing on the same turn honor the first terminal");
        replay.finish(1, "previous");
        const auto& entries = replay.history.entries();
        check(entries.size() == (finalFirst ? 2u : 1u)
                  && entries.back().origin.seq == (finalFirst ? 2u : 1u),
              "only a valid Final that wins the race can enter history");
    }
}

void gapReleasesSuccessorOnce()
{
    Replay replay;
    replay.openTurn(1);
    replay.openTurn(2);
    replay.finish(2, "received out of order");
    check(replay.history.entries().empty(), "Final 2 is buffered before Gap 1");
    const auto timeout = replay.captions.accept(Gap{{firstRun, 1}, std::nullopt, GapReason::Timeout});
    const auto& entries = replay.history.entries();
    check(timeout.status == CaptionStatus::Accepted && timeout.gapReason == GapReason::Timeout
              && timeout.annotationCandidates == std::vector<HistoryId>{{1}}
              && entries.size() == 1 && entries.front().origin.seq == 2,
          "Gap 1 reports Timeout and releases Final 2 without allocating its own HistoryId");
    auto crossed = final(firstRun, 1, "late");
    ++crossed.sourceSpan.epoch;
    check(replay.captions.accept(crossed).status == CaptionStatus::Ignored
              && replay.finish(2, "received out of order").status == CaptionStatus::Ignored
              && entries.size() == 1,
          "released turns are ignored before validation and cannot append again");
}

void openLimitPreservesPendingFinal()
{
    Replay replay;
    for (std::uint64_t seq = 1; seq <= 64; ++seq) {
        replay.openTurn(seq);
    }
    replay.finish(64, "keep");
    check(replay.captions.accept(open(firstRun, 65)).status == CaptionStatus::Overflow,
          "the 65th unresolved turn surfaces a whole-run overflow");
    replay.captions.settleRun(firstRun);
    check(replay.history.entries().size() == 1 && replay.history.entries().front().origin.seq == 64,
          "recovering from overflow still releases previously received valid finals");
}

void versionedAnnotations()
{
    Replay replay;
    replay.history.setDictVersion({5});
    replay.add(1, "猫");
    replay.add(2, "犬");
    replay.history.navigate(HistoryDirection::Previous);
    check(replay.captions.accept(Annotated{{1}, {5}, {{0, 1, 7}}}).status
              == CaptionStatus::Accepted,
          "attach the current dictionary version to retained Japanese history");
    const auto initial = replay.captions.snapshot().main;
    check(initial && initial->annotation && initial->annotation->spans[0].entryId == 7,
          "attached spans appear with the selected caption");
    replay.captions.retireRun(firstRun);
    replay.captions.beginRun(secondRun);
    const auto newVersion = replay.history.setDictVersion({6});
    check(newVersion && !replay.history.find({1})->annotation,
          "new dictionary version removes old cached spans");
    check(!replay.history.setDictVersion({5})
              && replay.captions.accept(Annotated{{1}, {5}, {{0, 1, 8}}}).status
                  == CaptionStatus::Ignored,
          "stale dictionary traffic cannot invalidate or modify current history");
    check(replay.captions.accept(Annotated{{1}, {6}, {{0, 1, 9}}}).status
              == CaptionStatus::Accepted
              && replay.captions.snapshot().selected == HistoryId{1},
          "the current dictionary may annotate retained history from a prior run");
    replay.history.setLimit(1);
    replay.captions.accept(open(secondRun, 1, "en"));
    const auto english = replay.finish(1, "new", secondRun);
    const auto view = replay.captions.snapshot();
    check(english.annotationCandidates.empty() && view.selected == HistoryId{3}
              && view.canReturnToLive && !view.canPrevious && !view.canNext,
          "eviction repairs Browse even when only one entry remains and English isn't queued");
    check(replay.captions.accept(Annotated{{1}, {6}, {}}).status == CaptionStatus::Ignored,
          "a current dictionary reply for an evicted entry is ignored");
    replay.history.returnToLive();
    check(!replay.captions.snapshot().selected, "explicitly return to Live with one entry");
}

void releaseSchedulesOnlyRetainedEntries()
{
    Replay replay;
    replay.history.setLimit(1);
    replay.openTurn(1);
    replay.openTurn(2);
    replay.finish(2, "last");
    const auto released = replay.finish(1, "first");
    check(released.annotationCandidates == std::vector<HistoryId>{{2}},
          "do not schedule a Japanese final evicted by the same ordered release");
}

void defaultHistoryRetainsTen()
{
    Replay replay;
    for (std::uint64_t seq = 1; seq <= 11; ++seq) {
        replay.add(seq, "caption");
    }
    const auto& entries = replay.history.entries();
    check(entries.size() == 10 && entries.front().id == HistoryId{2}
              && entries.back().id == HistoryId{11},
          "default history applies a ten-entry limit on valid appends");
}

void workbenchSelection()
{
    Replay replay;
    replay.add(1, "one");
    replay.add(2, "two");
    check(replay.history.select({2}), "the workbench may select the newest final for lookup");
    auto snapshot = replay.captions.snapshot();
    check(snapshot.selected == HistoryId{2} && !snapshot.preview && !snapshot.processing,
          "selecting the live final does not duplicate it");
    check(!replay.history.select({9}), "ignore a stale or unknown workbench ID");
    replay.openTurn(3);
    check(replay.captions.snapshot().processing, "an open turn reports active processing");
    replay.finish(3, "three");
    snapshot = replay.captions.snapshot();
    check(snapshot.main && snapshot.main->text == "two" && snapshot.preview &&
              snapshot.preview->text == "three" && !snapshot.processing,
          "a final appears below the selected entry and clears processing");
    check(replay.history.navigate(HistoryDirection::Next) && !replay.captions.snapshot().selected,
          "advancing to the most recent final returns to automatic following");
}

struct Case {
    std::string_view name;
    void (*run)();
};

constexpr Case cases[] = {
    {"out_of_order_finals", outOfOrderFinals},
    {"deferred_eviction", deferredEvictionRepairsSelection},
    {"draft_ordering", draftOrdering},
    {"text_limits", limitsAndPunctuation},
    {"fault_settlement", faultSettlesBeforeRetirement},
    {"protocol_faults", protocolFaultsStopAdmission},
    {"buffered_gap_conflict", bufferedGapRejectsConflictingRetry},
    {"buffered_terminal_epoch", bufferedAlternateTerminalRejectsCrossEpoch},
    {"terminal_race", timeoutAndSuccessKeepFirstTerminal},
    {"gap_release", gapReleasesSuccessorOnce},
    {"open_limit", openLimitPreservesPendingFinal},
    {"versioned_annotations", versionedAnnotations},
    {"retained_annotation_candidates", releaseSchedulesOnlyRetainedEntries},
    {"default_history_limit", defaultHistoryRetainsTen},
    {"workbench_selection", workbenchSelection},
};

}  // namespace

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::cerr << "Expected one caption replay case name\n";
        return EXIT_FAILURE;
    }
    for (const auto& test : cases) {
        if (test.name == argv[1]) {
            try {
                test.run();
                return EXIT_SUCCESS;
            } catch (const std::exception& failure) {
                std::cerr << test.name << ": " << failure.what() << '\n';
                return EXIT_FAILURE;
            }
        }
    }
    std::cerr << "Unknown caption replay case: " << argv[1] << '\n';
    return EXIT_FAILURE;
}
