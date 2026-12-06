#pragma once
#include "core/SessionEvents.h"
#include <string_view>

namespace myasr::cloud {
// Both HTTP upload and the WebSocket upgrade accept bounded HTTP error bodies.
core::WaitReason classifyHttpFailure(unsigned status, std::string_view body);
std::optional<core::TimePoint> retryAfter(std::string_view header, core::TimePoint now,
                                          std::chrono::system_clock::time_point wall);
} // namespace myasr::cloud
