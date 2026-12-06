#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <suzu/win/protocol/errors.h>

namespace suzu::win::protocol {

inline constexpr uint16_t kProtocolMajorV1 = 1;
inline constexpr uint16_t kProtocolMinorV0 = 0;

enum class ChannelKind : uint8_t {
  kInput = 1,
  kControl = 2,
};

enum class ClientArch : uint8_t {
  kUnknown = 0,
  kX86 = 1,
  kX64 = 2,
  kArm64 = 3,
};

inline constexpr uint64_t kCapNone = 0;
inline constexpr uint64_t kCapPing = 1ull << 0;
inline constexpr uint64_t kCapInputSession = 1ull << 1;
inline constexpr uint64_t kCapControlStatus = 1ull << 2;

struct HelloRequest {
  ChannelKind channel = ChannelKind::kInput;
  uint16_t protocol_major = kProtocolMajorV1;
  uint16_t min_minor = kProtocolMinorV0;
  uint16_t max_minor = kProtocolMinorV0;
  uint64_t capabilities = kCapPing;
  ClientArch client_arch = ClientArch::kUnknown;
  std::string client_name;
};

struct HelloResponse {
  uint16_t protocol_major = kProtocolMajorV1;
  uint16_t negotiated_minor = kProtocolMinorV0;
  uint64_t capabilities = kCapNone;
  std::string server_instance_id;
};

struct ServerVersionPolicy {
  uint16_t protocol_major = kProtocolMajorV1;
  uint16_t min_minor = kProtocolMinorV0;
  uint16_t max_minor = kProtocolMinorV0;
  uint64_t input_capabilities = kCapPing;
  uint64_t control_capabilities = kCapPing | kCapControlStatus;
};

struct ErrorResponse {
  ErrorCode code = ErrorCode::kInternalError;
  std::string detail;
};

struct PingRequest {
  uint64_t nonce = 0;
  std::string echo_tag;
};

struct PingResponse {
  uint64_t nonce = 0;
  std::string echo_tag;
  std::string server_instance_id;
};

ErrorCode NegotiateHello(const HelloRequest& request,
                         const ServerVersionPolicy& policy,
                         const std::string& server_instance_id,
                         HelloResponse& out_response);

ErrorCode EncodeHelloRequest(const HelloRequest& msg,
                             std::vector<uint8_t>& out_payload);
ErrorCode DecodeHelloRequest(const std::vector<uint8_t>& payload,
                             HelloRequest& out_msg);

ErrorCode EncodeHelloResponse(const HelloResponse& msg,
                              std::vector<uint8_t>& out_payload);
ErrorCode DecodeHelloResponse(const std::vector<uint8_t>& payload,
                              HelloResponse& out_msg);

ErrorCode EncodeErrorResponse(const ErrorResponse& msg,
                              std::vector<uint8_t>& out_payload);
ErrorCode DecodeErrorResponse(const std::vector<uint8_t>& payload,
                              ErrorResponse& out_msg);

ErrorCode EncodePingRequest(const PingRequest& msg,
                            std::vector<uint8_t>& out_payload);
ErrorCode DecodePingRequest(const std::vector<uint8_t>& payload,
                            PingRequest& out_msg);

ErrorCode EncodePingResponse(const PingResponse& msg,
                             std::vector<uint8_t>& out_payload);
ErrorCode DecodePingResponse(const std::vector<uint8_t>& payload,
                             PingResponse& out_msg);

}  // namespace suzu::win::protocol
