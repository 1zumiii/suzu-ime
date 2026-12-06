#pragma once

#include <cstdint>
#include <string_view>

namespace suzu::win::protocol {

enum class ErrorCode : uint16_t {
  kOk = 0,
  kVersionMismatch = 1,
  kMalformedPayload = 2,
  kUnauthorized = 3,
  kServerNotReady = 4,
  kQueueFull = 5,
  kInternalError = 6,
  kUnknownMessageType = 7,
  kFrameTooLarge = 8,
  kBadMagic = 9,
  kUnsupportedFrameVersion = 10,
  kSessionNotFound = 11,
};

constexpr std::string_view ErrorCodeName(ErrorCode code) noexcept {
  switch (code) {
    case ErrorCode::kOk:
      return "ok";
    case ErrorCode::kVersionMismatch:
      return "version_mismatch";
    case ErrorCode::kMalformedPayload:
      return "malformed_payload";
    case ErrorCode::kUnauthorized:
      return "unauthorized";
    case ErrorCode::kServerNotReady:
      return "server_not_ready";
    case ErrorCode::kQueueFull:
      return "queue_full";
    case ErrorCode::kInternalError:
      return "internal_error";
    case ErrorCode::kUnknownMessageType:
      return "unknown_message_type";
    case ErrorCode::kFrameTooLarge:
      return "frame_too_large";
    case ErrorCode::kBadMagic:
      return "bad_magic";
    case ErrorCode::kUnsupportedFrameVersion:
      return "unsupported_frame_version";
    case ErrorCode::kSessionNotFound:
      return "session_not_found";
  }
  return "unknown";
}

}  // namespace suzu::win::protocol
