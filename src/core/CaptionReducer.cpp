#include "core/CaptionReducer.h"

#include <algorithm>
#include <string_view>
#include <type_traits>
#include <utility>

namespace myasr::core {
namespace {

enum class TextKind { Invalid, Blank, Visible };

bool isUnicodeWhiteSpace(char32_t codePoint)
{
    return (codePoint >= 0x0009 && codePoint <= 0x000d)
        || codePoint == 0x0020 || codePoint == 0x0085 || codePoint == 0x00a0
        || codePoint == 0x1680 || (codePoint >= 0x2000 && codePoint <= 0x200a)
        || codePoint == 0x2028 || codePoint == 0x2029 || codePoint == 0x202f
        || codePoint == 0x205f || codePoint == 0x3000;
}

TextKind classifyText(std::string_view text)
{
    auto result = TextKind::Blank;
    while (!text.empty()) {
        const auto first = static_cast<unsigned char>(text.front());
        char32_t codePoint = first;
        char32_t minimum = 0;
        std::size_t length = 1;
        if (first >= 0xc2 && first <= 0xdf) {
            codePoint = first & 0x1f;
            minimum = 0x80;
            length = 2;
        } else if (first >= 0xe0 && first <= 0xef) {
            codePoint = first & 0x0f;
            minimum = 0x800;
            length = 3;
        } else if (first >= 0xf0 && first <= 0xf4) {
            codePoint = first & 0x07;
            minimum = 0x10000;
            length = 4;
        } else if (first >= 0x80) {
            return TextKind::Invalid;
        }
        if (text.size() < length) {
            return TextKind::Invalid;
        }
        for (std::size_t index = 1; index < length; ++index) {
            const auto next = static_cast<unsigned char>(text[index]);
            if ((next & 0xc0) != 0x80) {
                return TextKind::Invalid;
            }
            codePoint = (codePoint << 6) | (next & 0x3f);
        }
        if (codePoint < minimum || codePoint > 0x10ffff
            || (codePoint >= 0xd800 && codePoint <= 0xdfff)) {
            return TextKind::Invalid;
        }
        if (!isUnicodeWhiteSpace(codePoint)) {
            result = TextKind::Visible;
        }
        text.remove_prefix(length);
    }
    return result;
}

template <typename Source>
bool sameCoordinates(const SourcePosition& begin, const Source& other)
{
    return begin.epoch == other.epoch && begin.sampleRate == other.sampleRate;
}

bool validSpan(const SourceSpan& span)
{
    return span.sampleRate != 0 && span.endFrame >= span.beginFrame;
}

CaptionLine historyLine(const HistoryEntry& entry)
{
    return {entry.origin, entry.id, entry.originalUtf8, false, entry.annotation,entry.sourceSpan};
}

template <typename TurnEvent>
RunKey runOf(const TurnEvent& event)
{
    return event.turn.run;
}

RunKey runOf(const StreamGap& event)
{
    return event.run;
}

}  // namespace

bool validCaptionUtf8(std::string_view text)
{
    return classifyText(text) != TextKind::Invalid;
}

std::optional<std::size_t> CaptionReducer::RunState::rowIndex(std::uint64_t seq) const
{
    if (rows.empty() || seq < rows.front().registration.turn.seq || seq > lastOpened) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(seq - rows.front().registration.turn.seq);
}

void CaptionReducer::beginRun(RunKey run)
{
    if (!run_ || run_->key != run) {
        run_.emplace(run);
    }
}

CaptionResult CaptionReducer::accept(CaptionEvent event)
{
    return std::visit([this](auto&& message) -> CaptionResult {
        using Event = std::remove_cvref_t<decltype(message)>;
        if constexpr (std::is_same_v<Event, Annotated>) {
            return {history_.attach(std::move(message)) ? CaptionStatus::Accepted
                                                       : CaptionStatus::Ignored};
        } else {
            if (!run_ || !run_->accepting || run_->key != runOf(message)) {
                return {};
            }
            return handle(std::move(message));
        }
    }, std::move(event));
}

CaptionResult CaptionReducer::settleRun(RunKey run)
{
    if (!run_ || run_->key != run) {
        return {};
    }
    run_->accepting = false;
    for (auto& row : run_->rows) {
        if (std::holds_alternative<OpenText>(row.state)) {
            row.state = Gap{row.registration.turn, std::nullopt, GapReason::Cancelled};
        }
    }
    return release();
}

void CaptionReducer::retireRun(RunKey run)
{
    if (run_ && run_->key == run) {
        run_.reset();
    }
}

CaptionResult CaptionReducer::handle(Open event)
{
    const auto seq = event.turn.seq;
    if (seq != 0 && seq <= run_->lastOpened) {
        const auto index = run_->rowIndex(seq);
        if (index && run_->rows[*index].registration != event) {
            return failRun(CaptionStatus::ProtocolError, GapReason::ProtocolViolation);
        }
        return {};
    }
    const auto& begin = event.sourceBegin;
    const auto& previous = run_->lastSourceBegin;
    if (seq == 0 || seq - 1 != run_->lastOpened || begin.sampleRate == 0 || event.language.empty()
        || (previous && (!sameCoordinates(*previous, begin) || begin.frame < previous->frame))) {
        return failRun(CaptionStatus::ProtocolError, GapReason::ProtocolViolation);
    }
    if (run_->rows.size() >= maxPendingCaptionTurns) {
        return failRun(CaptionStatus::Overflow, GapReason::CapacityExceeded);
    }

    run_->lastSourceBegin = begin;
    run_->lastOpened = seq;
    run_->rows.push_back({std::move(event)});
    return {CaptionStatus::Accepted};
}

CaptionResult CaptionReducer::handle(Draft event)
{
    const auto seq = event.turn.seq;
    if (seq == 0 || seq > run_->lastOpened) {
        return failRun(CaptionStatus::ProtocolError, GapReason::ProtocolViolation);
    }
    const auto index = run_->rowIndex(seq);
    if (!index) {
        return {};
    }
    auto* open = std::get_if<OpenText>(&run_->rows[*index].state);
    if (!open || open->frozen || (open->revision && event.revision <= *open->revision)) {
        return {};
    }
    if (event.completeUtf8.size() > maxCaptionTextBytes) {
        open->frozen = true;
        return {};
    }

    const auto kind = classifyText(event.completeUtf8);
    if (kind == TextKind::Invalid) {
        return {};
    }
    open->revision = event.revision;
    if (kind == TextKind::Visible) {
        open->draft = std::move(event.completeUtf8);
        run_->displayed = std::max(run_->displayed, seq);
    } else {
        open->draft.reset();
    }
    return {CaptionStatus::Accepted};
}

CaptionResult CaptionReducer::handle(Final event)
{
    const auto seq = event.turn.seq;
    if (seq == 0 || seq > run_->lastOpened) {
        return failRun(CaptionStatus::ProtocolError, GapReason::ProtocolViolation);
    }
    const auto index = run_->rowIndex(seq);
    if (!index) {
        return {};
    }
    auto& row = run_->rows[*index];
    const auto& begin = row.registration.sourceBegin;
    if (!validSpan(event.sourceSpan) || !sameCoordinates(begin, event.sourceSpan)
        || begin.frame != event.sourceSpan.beginFrame) {
        return failRun(CaptionStatus::ProtocolError, GapReason::ProtocolViolation);
    }

    if (const auto* final = std::get_if<FinalText>(&row.state)) {
        if (final->event != event) {
            return failRun(CaptionStatus::ProtocolError, GapReason::ProtocolViolation);
        }
        return {};
    }
    if (!std::holds_alternative<OpenText>(row.state)) {
        return {};
    }
    if (event.authoritativeUtf8.size() > maxCaptionTextBytes) {
        row.state = RejectedFinal{};
        return release(GapReason::TextLimit, event.sourceSpan);
    }
    const auto kind = classifyText(event.authoritativeUtf8);
    if (kind == TextKind::Invalid) {
        row.state = RejectedFinal{};
        return release(GapReason::InvalidText, event.sourceSpan);
    }
    const bool visible = kind == TextKind::Visible;
    if (visible) {
        run_->displayed = std::max(run_->displayed, seq);
    }
    row.state = FinalText{std::move(event), visible};
    return release();
}

CaptionResult CaptionReducer::handle(Gap event)
{
    const auto seq = event.turn.seq;
    if (seq == 0 || seq > run_->lastOpened) {
        return failRun(CaptionStatus::ProtocolError, GapReason::ProtocolViolation);
    }
    const auto index = run_->rowIndex(seq);
    if (!index) {
        return {};
    }
    auto& row = run_->rows[*index];
    const auto& begin = row.registration.sourceBegin;
    if (event.sourceSpan
        && (!validSpan(*event.sourceSpan) || !sameCoordinates(begin, *event.sourceSpan)
            || event.sourceSpan->beginFrame < begin.frame)) {
        return failRun(CaptionStatus::ProtocolError, GapReason::ProtocolViolation);
    }

    if (const auto* previous = std::get_if<Gap>(&row.state)) {
        if (previous->sourceSpan != event.sourceSpan || previous->reason != event.reason || previous->fileSize != event.fileSize) {
            return failRun(CaptionStatus::ProtocolError, GapReason::ProtocolViolation);
        }
        return {};
    }
    if (!std::holds_alternative<OpenText>(row.state)) {
        return {};
    }
    const auto reason = event.reason;
    const auto fileSize = event.fileSize;
    const auto source = event.sourceSpan;
    row.state = std::move(event);
    auto result = release(reason, source);
    result.fileSize = fileSize;
    return result;
}

CaptionResult CaptionReducer::handle(StreamGap event)
{
    const auto& begin = run_->lastSourceBegin;
    if (event.sourceSpan && (!validSpan(*event.sourceSpan)
                            || (begin && !sameCoordinates(*begin, *event.sourceSpan)))) {
        return failRun(CaptionStatus::ProtocolError, GapReason::ProtocolViolation);
    }
    auto result=failRun(CaptionStatus::StreamInterrupted, event.reason);
    result.sourceSpan=event.sourceSpan;
    return result;
}

CaptionResult CaptionReducer::failRun(CaptionStatus status, GapReason reason)
{
    run_->accepting = false;
    return {status, reason};
}

CaptionResult CaptionReducer::release(std::optional<GapReason> reason, std::optional<SourceSpan> source)
{
    CaptionResult result{CaptionStatus::Accepted, reason};
    result.sourceSpan = source;
    auto& rows = run_->rows;
    while (!rows.empty() && !std::holds_alternative<OpenText>(rows.front().state)) {
        auto& row = rows.front();
        if (auto* final = std::get_if<FinalText>(&row.state); final && final->visible) {
            const bool japanese = row.registration.language == "ja";
            const auto id = history_.append(std::move(final->event),
                                            std::move(row.registration.language));
            if (japanese) {
                result.annotationCandidates.push_back(id);
            }
        }
        rows.pop_front();
    }

    std::erase_if(result.annotationCandidates, [this](HistoryId id) { return !history_.find(id); });
    return result;
}

std::optional<CaptionLine> CaptionReducer::liveLine() const
{
    if (run_) {
        if (const auto index = run_->rowIndex(run_->displayed)) {
            const auto& row = run_->rows[*index];
            if (const auto* open = std::get_if<OpenText>(&row.state); open && open->draft) {
                return CaptionLine{row.registration.turn, std::nullopt, *open->draft, true,
                                   {},{},open->revision.value_or(0)};
            }
            if (const auto* final = std::get_if<FinalText>(&row.state); final && final->visible) {
                return CaptionLine{row.registration.turn, std::nullopt, final->event.authoritativeUtf8,
                                   false, {},final->event.sourceSpan};
            }
        }
    }
    if (!history_.entries().empty()) {
        return historyLine(history_.entries().back());
    }
    return std::nullopt;
}

CaptionSnapshot CaptionReducer::snapshot() const
{
    CaptionSnapshot result;
    result.selected = history_.selected();
    result.canPrevious = history_.canNavigate(HistoryDirection::Previous);
    result.canNext = history_.canNavigate(HistoryDirection::Next);
    result.canReturnToLive = result.selected.has_value();
    result.processing = run_ && run_->accepting && std::ranges::any_of(run_->rows, [](const Row& row) {
        return std::holds_alternative<OpenText>(row.state);
    });
    if (result.selected) {
        result.main = historyLine(*history_.find(*result.selected));
        auto live = liveLine();
        if (live && live->turn != result.main->turn) {
            result.preview = std::move(live);
        }
    } else {
        result.main = liveLine();
    }
    return result;
}

}  // namespace myasr::core
