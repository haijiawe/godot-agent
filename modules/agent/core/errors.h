#pragma once

namespace agent {

// Stable result codes. They are wire-visible in the future external adapter;
// do not rename without updating docs/01 and the G1 contract probe.
namespace err {
constexpr const char *OK = "ok";
constexpr const char *INVALID_PARAMS = "invalid_params";
constexpr const char *PATH_DENIED = "path_denied";
constexpr const char *NOT_FOUND = "not_found";
constexpr const char *STALE_HANDLE = "stale_handle";
constexpr const char *NOT_VISIBLE = "not_visible";
constexpr const char *POLICY_DENIED = "policy_denied";
constexpr const char *CONFIRMATION_REQUIRED = "confirmation_required";
constexpr const char *UNKNOWN_TOKEN = "unknown_token";
constexpr const char *CANCELLED = "cancelled";
constexpr const char *TIMEOUT = "timeout";
constexpr const char *BUSY = "busy";
constexpr const char *CONFLICT = "conflict";
constexpr const char *TOO_LARGE = "too_large";
constexpr const char *DECODE_FAILED = "decode_failed";
constexpr const char *INVALID_PATCH = "invalid_patch";
constexpr const char *PARSE_FAILED = "parse_failed";
constexpr const char *WRITE_FAILED = "write_failed";
constexpr const char *PRECONDITION_FAILED = "precondition_failed";
constexpr const char *PROCESS_FAILED = "process_failed";
constexpr const char *UNSUPPORTED = "unsupported";
constexpr const char *INTERNAL = "internal";
} // namespace err

} // namespace agent
