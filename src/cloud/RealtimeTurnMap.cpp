#include "cloud/RealtimeTurnMap.h"
#include <algorithm>
#include <QDebug>

namespace myasr::cloud {
using namespace core;
using namespace std::chrono_literals;
namespace {
using Json = nlohmann::json;
const std::string *stringField(const Json &j, const char *key) {
    auto it = j.find(key);
    return it == j.end() ? nullptr : it->get_ptr<const std::string *>();
}
const std::string *item(const Json &j) {
    auto id = stringField(j, "item_id");
    return id && !id->empty() && id->size() <= 512 ? id : nullptr;
}
bool indexZero(const Json &j) {
    auto it = j.find("content_index");
    return it != j.end() && it->is_number_integer() && *it == 0;
}
} // namespace
void RealtimeTurnMap::render(const RealtimeTurn &t, Text &text) {
    if (t.nonzero && !text.frozen && !text.final && !text.gap && text.revision > text.published) {
        inbox_.publish(Draft{t.key, text.revision, text.draft});
        text.published = text.revision;
    }
}
bool RealtimeTurnMap::eligibleFailure(const Json &j, TimePoint received) const {
    const auto *id = item(j);
    const auto *eventId = stringField(j, "event_id");
    if (!id || !indexZero(j) || (eventId && eventId->size() > 512))
        return false;
    std::lock_guard lock(eligibility_);
    if (retired_.contains(*id))
        return false;
    // Expired orphan state makes this message unbindable even if the worker is asleep.
    if (std::ranges::any_of(evidence_,
                            [&](const auto &p) { return p.second.early && received >= p.second.expires; }))
        return false;
    const auto it = evidence_.find(*id);
    if (it == evidence_.end())
        return !unbound_.empty();
    const auto &status = it->second;
    return received < status.expires && !status.terminal && (!eventId || !status.seen.contains(*eventId));
}
std::set<uint64_t> RealtimeTurnMap::candidates() const {
    std::lock_guard lock(eligibility_);
    return unbound_;
}
void RealtimeTurnMap::markSent(uint64_t seq) {
    std::lock_guard lock(eligibility_);
    unbound_.insert(seq);
}
void RealtimeTurnMap::audioProgress(const RealtimeTurn &turn, TimePoint now) {
    for (auto &[id, row] : early_) {
        if (row.candidates.contains(turn.key.seq)) {
            row.expires = now + 40s;
            std::lock_guard lock(eligibility_);
            evidence_.at(id).expires = row.expires;
        }
        if (row.preview == turn.key.seq)
            render(turn, row.text);
    }
}
void RealtimeTurnMap::retire(const std::string &id, std::optional<GapReason> gap) {
    auto it = bound_.find(id);
    auto &row = it->second;
    if (row.text.received) {
        Measurement response{Milestone::Response,row.turn.key,row.turn.source};
        response.observed=*row.text.received;
        inbox_.metrics().record(response);
    }
    if (!gap)
        gap = row.text.gap;
    if (gap)
        inbox_.publish(Gap{row.turn.key, row.turn.source, *gap});
    else
        inbox_.publish(Final{row.turn.key, row.turn.source,
                             row.turn.nonzero ? std::move(*row.text.final) : std::string{}});
    {
        std::lock_guard lock(eligibility_);
        evidence_.erase(id);
        retired_.insert(id);
    }
    bound_.erase(it);
}
bool RealtimeTurnMap::ack(const Json &j, const std::string &id, std::optional<RealtimeTurn> &pending,
                          TimePoint now) {
    if (bound_.contains(id))
        return true;
    if (!pending)
        return false;
    if (auto it = j.find("previous_item_id"); it != j.end() && !previous_.empty() && *it != previous_)
        return false;
    const auto seq = pending->key.seq;
    auto match = early_.find(id);
    if (match != early_.end() && !match->second.candidates.contains(seq))
        return false;
    for (auto &[other, row] : early_) {
        if (other == id)
            continue;
        row.candidates.erase(seq);
        if (row.preview == seq || row.candidates.empty())
            return false;
        row.expires = now + 40s;
        std::lock_guard lock(eligibility_);
        evidence_.at(other).expires = row.expires;
    }
    if (bound_.size() == 8) {
        auto oldest =
            std::ranges::min_element(bound_, {}, [](const auto &p) { return p.second.turn.key.seq; });
        retire(oldest->first, GapReason::CapacityExceeded);
    }
    if (retired_.size() + bound_.size() >= connectionTurnLimit)
        return false;
    auto it = bound_.emplace(id, Bound{*pending, now + 15s, {}}).first;
    {
        std::lock_guard lock(eligibility_);
        auto &status = evidence_[id];
        status.expires = it->second.expires;
        status.early = false;
        unbound_.erase(seq);
    }
    previous_ = id;
    pending.reset();
    if (match != early_.end()) {
        it->second.text = std::move(match->second.text);
        early_.erase(match);
    }
    if (it->second.text.final || it->second.text.gap)
        retire(id);
    else
        render(it->second.turn, it->second.text);
    return true;
}
bool RealtimeTurnMap::ignored() {
    if (ignored_ == 1024)
        return true;
    ++ignored_;
    if ((ignored_ & (ignored_ - 1)) == 0)
        qWarning("Realtime transcription ignored malformed or unassociated events (count=%u)", ignored_);
    return true;
}
bool RealtimeTurnMap::message(const Json &j, const std::optional<RealtimeTurn> &current,
                              std::optional<RealtimeTurn> &pending, const std::set<uint64_t> &candidates,
                              bool commitSent, TimePoint now) {
    const auto *type = stringField(j, "type"), *id = item(j);
    if (!type)
        return true;
    const bool committed = *type == "input_audio_buffer.committed";
    const bool delta = *type == "conversation.item.input_audio_transcription.delta";
    const bool final = *type == "conversation.item.input_audio_transcription.completed";
    if (!committed && !delta && !final && *type != "conversation.item.input_audio_transcription.failed")
        return true;
    if (!id)
        return ignored();
    if (retired_.contains(*id))
        return true;
    const auto *eventId = stringField(j, "event_id");
    if (eventId && eventId->size() > 512)
        return ignored();
    if (committed)
        return (commitSent || bound_.contains(*id)) && ack(j, *id, pending, now);
    if (!indexZero(j))
        return ignored();
    const auto *value = stringField(j, delta ? "delta" : "transcript");
    if ((delta || final) && !value)
        return ignored();
    Text *text{};
    const RealtimeTurn *turn{};
    auto b = bound_.find(*id);
    if (b != bound_.end()) {
        turn = &b->second.turn;
        text = &b->second.text;
    } else {
        auto it = early_.find(*id);
        if (it == early_.end()) {
            Early row{candidates, {}, now + 40s, {}};
            if (row.candidates.empty())
                return ignored();
            if (early_.size() == 4)
                return false;
            it = early_.emplace(*id, std::move(row)).first;
            std::lock_guard lock(eligibility_);
            evidence_.emplace(*id, ItemEvidence{it->second.expires, true});
        }
        auto &row = it->second;
        if (row.candidates.size() == 1 && !row.preview && delta) {
            auto seq = *row.candidates.begin();
            if (std::ranges::none_of(early_, [&](const auto &p) { return p.second.preview == seq; }))
                row.preview = seq;
        }
        if (current && row.preview == current->key.seq)
            turn = &*current;
        if (pending && row.preview == pending->key.seq)
            turn = &*pending;
        text = &row.text;
    }
    if (text->gap || text->final)
        return true;
    {
        std::lock_guard lock(eligibility_);
        auto &status = evidence_.at(*id);
        if (eventId && status.seen.contains(*eventId))
            return true;
        if (delta) {
            if (text->frozen)
                return true;
            if (value->size() > maxCaptionTextBytes - text->draft.size() ||
                (eventId && status.seen.size() == 1024)) {
                text->frozen = true;
                std::string{}.swap(text->draft);
                return true;
            }
            if (eventId)
                status.seen.insert(*eventId);
        } else {
            status.terminal = true;
            status.seen.clear();
        }
    }
    if (delta) {
        text->draft += *value;
        ++text->revision;
        if (turn)
            render(*turn, *text);
        return true;
    }
    text->received=now;
    if (!final)
        text->gap = GapReason::RecognitionFailed;
    else if (value->size() > maxCaptionTextBytes)
        text->gap = GapReason::TextLimit;
    else
        text->final = *value;
    std::string{}.swap(text->draft);
    if (b != bound_.end())
        retire(*id);
    return true;
}
TimePoint RealtimeTurnMap::deadline() const {
    auto result = TimePoint::max();
    for (const auto &[id, row] : early_)
        result = std::min(result, row.expires);
    for (const auto &[id, row] : bound_)
        result = std::min(result, row.expires);
    return result;
}
bool RealtimeTurnMap::expire(TimePoint now) {
    for (auto it = bound_.begin(); it != bound_.end();) {
        auto &row = *it++;
        if (row.second.expires <= now) {
            retire(row.first, GapReason::Timeout);
        }
    }
    return std::ranges::none_of(early_, [&](const auto &p) { return p.second.expires <= now; });
}
void RealtimeTurnMap::abandon(GapReason reason) {
    for (auto &[id, row] : bound_)
        inbox_.publish(Gap{row.turn.key, row.turn.source, reason});
    early_.clear();
    bound_.clear();
}
} // namespace myasr::cloud
