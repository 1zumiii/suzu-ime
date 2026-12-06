#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <suzu/win/protocol/errors.h>

namespace suzu::win::protocol {

inline constexpr std::array<uint8_t, 4> kFrameMagic = {'S', 'Z', 'P', '1'};
inline constexpr uint16_t kFrameFormatVersion = 1;
inline constexpr size_t kFrameHeaderSize = 16;
inline constexpr uint32_t kMaxFramePayloadSize = 1024u * 1024u;  // 1 MiB

enum class MessageType : uint16_t {
  kHelloRequest = 0x0001,
  kHelloResponse = 0x0002,
  kErrorResponse = 0x0003,
  kPingRequest = 0x0004,
  kPingResponse = 0x0005,
};

constexpr bool IsKnownMessageType(uint16_t raw_type) noexcept {
  switch (static_cast<MessageType>(raw_type)) {
    case MessageType::kHelloRequest:
    case MessageType::kHelloResponse:
    case MessageType::kErrorResponse:
    case MessageType::kPingRequest:
    case MessageType::kPingResponse:
      return true;
  }
  return false;
}

struct FrameHeader {
  uint16_t frame_version = kFrameFormatVersion;
  uint16_t message_type = 0;
  uint32_t payload_size = 0;
  uint32_t request_id = 0;
};

struct Frame {
  FrameHeader header;
  std::vector<uint8_t> payload;
};

ErrorCode EncodeFrame(uint16_t message_type,
                      uint32_t request_id,
                      const std::vector<uint8_t>& payload,
                      std::vector<uint8_t>& out_bytes);

ErrorCode DecodeFrameHeader(const uint8_t* data,
                            size_t size,
                            FrameHeader& out_header);

class FrameDecoder {
 public:
  // Appends incoming bytes and validates the header as soon as 16 bytes arrive
  // (before allocating or retaining payload beyond kMaxFramePayloadSize).
  ErrorCode Feed(const uint8_t* data, size_t size);

  // Extracts the next complete frame if available.
  std::optional<Frame> PopFrame();

  void Reset();

 private:
  std::vector<uint8_t> buffer_;
  std::optional<FrameHeader> pending_header_;
  bool failed_ = false;
  ErrorCode failure_code_ = ErrorCode::kOk;
};

}  // namespace suzu::win::protocol
