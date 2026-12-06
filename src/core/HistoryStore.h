#pragma once

#include "core/Events.h"

#include <deque>

namespace myasr::core {

struct Annotation {
    DictVersion version;
    std::vector<WordSpan> spans;
    bool operator==(const Annotation&) const = default;
};

struct HistoryEntry {
    HistoryId id;
    TurnKey origin;
    SourceSpan sourceSpan;
    std::string language;
    std::string originalUtf8;
    std::optional<Annotation> annotation;
};

enum class HistoryDirection { Previous, Next };

class HistoryStore {
public:
    static constexpr std::size_t minLimit = 1;
    static constexpr std::size_t maxLimit = 50;
    static constexpr std::size_t defaultLimit = 10;

    bool setLimit(std::size_t limit);
    bool navigate(HistoryDirection direction);
    bool select(HistoryId id);
    void returnToLive();

    bool setDictVersion(DictVersion version);
    bool attach(Annotated annotation);
    std::optional<DictVersion> dictVersion() const { return dictVersion_; }

    const std::deque<HistoryEntry>& entries() const { return entries_; }
    const HistoryEntry* find(HistoryId id) const;
    std::optional<HistoryId> selected() const { return selected_; }
    bool canNavigate(HistoryDirection direction) const;

private:
    friend class CaptionReducer;
    HistoryId append(Final final, std::string language);
    std::optional<std::size_t> indexOf(HistoryId id) const;

    std::deque<HistoryEntry> entries_;
    std::size_t limit_ = defaultLimit;
    HistoryId nextId_{1};
    std::optional<HistoryId> selected_;
    std::optional<DictVersion> dictVersion_;
};

}  // namespace myasr::core
