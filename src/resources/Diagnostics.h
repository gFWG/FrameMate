#pragma once
#include "core/Metrics.h"
#include <QString>
#include <memory>

namespace myasr::resources {
class Diagnostics final : public core::Metrics {
public:
    explicit Diagnostics(QString logDirectory);
    ~Diagnostics() override;
    void finish();
    void queue(core::QueueKind, size_t, size_t, std::optional<core::TimePoint>) override;
    void input(uint64_t) override;
    void dropped(core::GapReason, const std::optional<core::SourceSpan>&) override;
    void record(const core::Measurement&) override;
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
}
