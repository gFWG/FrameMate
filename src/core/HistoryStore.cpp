#include "core/HistoryStore.h"

#include <utility>

namespace myasr::core {

bool HistoryStore::setLimit(std::size_t limit)
{
    if (limit < minLimit || limit > maxLimit) {
        return false;
    }
    limit_ = limit;
    return true;
}

HistoryId HistoryStore::append(Final final, std::string language)
{
    const auto id = nextId_;
    entries_.push_back({id, final.turn, std::move(final.sourceSpan), std::move(language),
                        std::move(final.authoritativeUtf8), std::nullopt});
    ++nextId_.value;
    while (entries_.size() > limit_) {
        entries_.pop_front();
    }
    if (selected_ && *selected_ < entries_.front().id) {
        selected_ = entries_.front().id;
    }
    return id;
}

std::optional<std::size_t> HistoryStore::indexOf(HistoryId id) const
{
    if (entries_.empty() || id < entries_.front().id || id > entries_.back().id) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(id.value - entries_.front().id.value);
}

const HistoryEntry* HistoryStore::find(HistoryId id) const
{
    const auto index = indexOf(id);
    return index ? &entries_[*index] : nullptr;
}

bool HistoryStore::canNavigate(HistoryDirection direction) const
{
    if (direction == HistoryDirection::Previous) {
        return selected_ ? *selected_ > entries_.front().id : entries_.size() >= 2;
    }
    return selected_ && *selected_ < entries_.back().id;
}

bool HistoryStore::navigate(HistoryDirection direction)
{
    if (!canNavigate(direction)) {
        return false;
    }
    if (direction == HistoryDirection::Previous) {
        if (selected_) {
            --selected_->value;
        } else {
            selected_ = entries_[entries_.size() - 2].id;
        }
    } else {
        ++selected_->value;
        if (*selected_ == entries_.back().id) {
            returnToLive();
        }
    }
    return true;
}

void HistoryStore::returnToLive()
{
    selected_.reset();
}

bool HistoryStore::select(HistoryId id)
{
    if (!indexOf(id)) {
        return false;
    }
    selected_ = id;
    return true;
}

bool HistoryStore::setDictVersion(DictVersion version)
{
    if (dictVersion_ && version <= *dictVersion_) {
        return false;
    }
    dictVersion_ = version;
    for (auto& entry : entries_) {
        entry.annotation.reset();
    }
    return true;
}

bool HistoryStore::attach(Annotated annotation)
{
    if (dictVersion_ != annotation.version) {
        return false;
    }
    const auto index = indexOf(annotation.historyId);
    if (!index || entries_[*index].language != "ja") {
        return false;
    }
    entries_[*index].annotation = Annotation{annotation.version, std::move(annotation.spans)};
    return true;
}

}  // namespace myasr::core
