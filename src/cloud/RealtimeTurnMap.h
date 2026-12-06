#pragma once
#include "core/ResultInbox.h"
#include "json.hpp"
#include <set>
namespace myasr::cloud {
struct RealtimeTurn {
    core::TurnKey key;
    core::SourceSpan source;
    bool nonzero{};
};
// Only the route executor mutates the map. The transport ingress checks eligibility for
// conclusive item errors before recording a repair condition in the generation's inbox.
class RealtimeTurnMap {
  public:
    explicit RealtimeTurnMap(core::ResultInbox &inbox) : inbox_(inbox) {}
    bool message(const nlohmann::json &, const std::optional<RealtimeTurn> &current,
                 std::optional<RealtimeTurn> &pending, const std::set<uint64_t> &candidates,
                 bool commitSent, core::TimePoint now);
    std::set<uint64_t> candidates() const;
    void markSent(uint64_t seq);
    void audioProgress(const RealtimeTurn &, core::TimePoint);
    bool eligibleFailure(const nlohmann::json &) const;
    bool expire(core::TimePoint);
    core::TimePoint deadline() const;
    bool empty() const { return bound_.empty() && early_.empty(); }
    void abandon(core::GapReason);

  private:
    struct Text {
        std::set<std::string> seen;
        std::string draft;
        uint64_t revision{}, published{};
        bool frozen{};
        std::optional<std::string> final;
        std::optional<core::GapReason> gap;
    };
    struct Early {
        std::set<uint64_t> candidates;
        std::optional<uint64_t> preview;
        core::TimePoint expires;
        Text text;
    };
    struct Bound {
        RealtimeTurn turn;
        core::TimePoint expires;
        Text text;
    };
    core::ResultInbox &inbox_;
    std::map<std::string, Early> early_;
    std::map<std::string, Bound> bound_;
    std::string previous_;
    unsigned ignored_{};
    bool ignored();
    mutable std::mutex eligibility_;
    std::set<std::string> retired_, liveIds_, earlyTerminals_;
    std::set<uint64_t> unbound_;
    void render(const RealtimeTurn &, Text &);
    bool ack(const nlohmann::json &, const std::string &, std::optional<RealtimeTurn> &, core::TimePoint);
    void retire(const std::string &, std::optional<core::GapReason> = {});
};
} // namespace myasr::cloud
