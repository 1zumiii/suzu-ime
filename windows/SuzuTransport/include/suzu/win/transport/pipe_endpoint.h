#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace suzu::win::transport {

enum class TransportStatus : int32_t {
  kOk = 0,
  kInvalidArgument = 1,
  kConnectFailed = 2,
  kTimeout = 3,
  kDisconnected = 4,
  kIoError = 5,
  kProtocolError = 6,
  kAccessDenied = 7,
  kStopped = 8,
};

constexpr std::string_view TransportStatusName(TransportStatus status) noexcept {
  switch (status) {
    case TransportStatus::kOk:
      return "ok";
    case TransportStatus::kInvalidArgument:
      return "invalid_argument";
    case TransportStatus::kConnectFailed:
      return "connect_failed";
    case TransportStatus::kTimeout:
      return "timeout";
    case TransportStatus::kDisconnected:
      return "disconnected";
    case TransportStatus::kIoError:
      return "io_error";
    case TransportStatus::kProtocolError:
      return "protocol_error";
    case TransportStatus::kAccessDenied:
      return "access_denied";
    case TransportStatus::kStopped:
      return "stopped";
  }
  return "unknown";
}

// Returns current process user SID string (e.g. "S-1-5-21-...").
bool GetCurrentUserSid(std::wstring& out_sid);

// Returns the user SID string for a given process ID (requires QUERY_LIMITED_INFORMATION).
bool GetProcessUserSid(uint32_t pid, std::wstring& out_sid);

// Returns current process Windows login session ID.
uint32_t GetCurrentSessionId();

// Builds the default session-scoped input named pipe path:
// \\.\pipe\Suzu.Input.<sid>.<session_id>
std::wstring BuildDefaultInputPipeName();

// Builds the default session-scoped control named pipe path:
// \\.\pipe\Suzu.Control.<sid>.<session_id>
std::wstring BuildDefaultControlPipeName();

// Builds the default session-scoped server mutex name:
// Local\SuzuServer.<sid>.<session_id>
std::wstring BuildDefaultServerMutexName();

// UTF-8 <-> UTF-16 helpers for explicit Windows boundary conversion.
bool Utf8ToWide(std::string_view utf8, std::wstring& out_wide);
bool WideToUtf8(std::wstring_view wide, std::string& out_utf8);

}  // namespace suzu::win::transport
