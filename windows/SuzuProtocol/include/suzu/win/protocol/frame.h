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

  // Input session messages (protocol v1.1+)
  kCreateSessionRequest = 0x0101,
  kCreateSessionResponse = 0x0102,
  kDestroySessionRequest = 0x0103,
  kDestroySessionResponse = 0x0104,
  kActivateSessionRequest = 0x0105,
  kDeactivateSessionRequest = 0x0106,
  kProcessKeyRequest = 0x0107,
  kCommandRequest = 0x0108,
  kSetHostContextRequest = 0x0109,
  kSnapshotResponse = 0x010A,
  kAckResponse = 0x010B,
  // 光标换词：不属于某个输入会话，TIP 在专用连接上调用（耗时可达数百毫秒）
  kCursorSwapRequest = 0x010C,
  kCursorSwapResponse = 0x010D,
  // 上屏结果（kCapPageCommit），回复 kAckResponse
  kCommitResultRequest = 0x010E,
  // 语音输入（kCapVoice）
  kVoiceRequest = 0x010F,
  kVoiceResponse = 0x0110,
  // 输入菜单状态查询与输入选项命令（kCapInputMenuState），桌面管理命令（kCapDesktopMenu）。
  kGetInputMenuStateRequest = 0x0111,
  kInputMenuStateResponse = 0x0112,
  kExecuteInputMenuCommandRequest = 0x0113,
  kExecuteInputMenuCommandResponse = 0x0114,

  // Control management messages (protocol v1.2+)
  kControlRequest = 0x0201,
  kControlResponse = 0x0202,

  // Dedicated .Render1 endpoint, independent of input protocol negotiation.
  kRenderRequest = 0x0301,
  kRenderResponse = 0x0302,
};

constexpr bool IsKnownMessageType(uint16_t raw_type) noexcept {
  switch (static_cast<MessageType>(raw_type)) {
    case MessageType::kHelloRequest:
    case MessageType::kHelloResponse:
    case MessageType::kErrorResponse:
    case MessageType::kPingRequest:
    case MessageType::kPingResponse:
    case MessageType::kCreateSessionRequest:
    case MessageType::kCreateSessionResponse:
    case MessageType::kDestroySessionRequest:
    case MessageType::kDestroySessionResponse:
    case MessageType::kActivateSessionRequest:
    case MessageType::kDeactivateSessionRequest:
    case MessageType::kProcessKeyRequest:
    case MessageType::kCommandRequest:
    case MessageType::kSetHostContextRequest:
    case MessageType::kSnapshotResponse:
    case MessageType::kAckResponse:
    case MessageType::kCursorSwapRequest:
    case MessageType::kCursorSwapResponse:
    case MessageType::kCommitResultRequest:
    case MessageType::kVoiceRequest:
    case MessageType::kVoiceResponse:
    case MessageType::kGetInputMenuStateRequest:
    case MessageType::kInputMenuStateResponse:
    case MessageType::kExecuteInputMenuCommandRequest:
    case MessageType::kExecuteInputMenuCommandResponse:
    case MessageType::kRenderRequest:
    case MessageType::kRenderResponse:
    case MessageType::kControlRequest:
    case MessageType::kControlResponse:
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
