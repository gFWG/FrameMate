#pragma once
#include "core/ResultInbox.h"
#include <string_view>

namespace myasr::cloud {
// Both HTTP upload and the WebSocket upgrade accept bounded HTTP error bodies.
// Credentials and proxy failures are conclusive at headers, even if the body never arrives.
std::optional<core::WaitReason> httpAccessFailure(unsigned status);
bool credentialErrorCode(std::string_view code);
bool transientHttpStatus(unsigned status);
core::WaitReason classifyHttpFailure(unsigned status, std::string_view body);
std::optional<core::TimePoint> retryAfter(std::string_view header, core::TimePoint now,
                                          std::chrono::system_clock::time_point wall);
// Call once for a verified transfer's response headers, before enqueuing the protocol event.
// Revoke and observation serialize in ResultInbox. Returns the absolute deadline for later reporting.
std::optional<core::TimePoint> observeHttpHeaders(core::ResultInbox &, core::RunKey, unsigned status,
                                                  std::string_view retryHeader, core::TimePoint received,
                                                  std::chrono::system_clock::time_point wall);
} // namespace myasr::cloud
