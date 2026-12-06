#include <suzu/win/protocol/messages.h>

#include <algorithm>

#include "wire_codec.h"

namespace suzu::win::protocol {

namespace {

bool IsValidChannel(uint8_t raw) noexcept {
  return raw == static_cast<uint8_t>(ChannelKind::kInput) ||
         raw == static_cast<uint8_t>(ChannelKind::kControl);
}

bool IsValidArch(uint8_t raw) noexcept {
  return raw <= static_cast<uint8_t>(ClientArch::kArm64);
}

}  // namespace

ErrorCode NegotiateHello(const HelloRequest& request,
                         const ServerVersionPolicy& policy,
                         const std::string& server_instance_id,
                         HelloResponse& out_response) {
  if (request.min_minor > request.max_minor ||
      policy.min_minor > policy.max_minor) {
    return ErrorCode::kVersionMismatch;
  }
  if (request.protocol_major != policy.protocol_major) {
    return ErrorCode::kVersionMismatch;
  }
  const uint16_t low = std::max(request.min_minor, policy.min_minor);
  const uint16_t high = std::min(request.max_minor, policy.max_minor);
  if (low > high) {
    return ErrorCode::kVersionMismatch;
  }

  const uint64_t server_caps = (request.channel == ChannelKind::kControl)
                                   ? policy.control_capabilities
                                   : policy.input_capabilities;

  out_response.protocol_major = policy.protocol_major;
  out_response.negotiated_minor = high;
  out_response.capabilities = request.capabilities & server_caps;
  out_response.server_instance_id = server_instance_id;
  return ErrorCode::kOk;
}

ErrorCode EncodeHelloRequest(const HelloRequest& msg,
                             std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU8(static_cast<uint8_t>(msg.channel));
  writer.WriteU8(static_cast<uint8_t>(msg.client_arch));
  writer.WriteU16(msg.protocol_major);
  writer.WriteU16(msg.min_minor);
  writer.WriteU16(msg.max_minor);
  writer.WriteU64(msg.capabilities);
  const ErrorCode err = writer.WriteString(msg.client_name);
  if (err != ErrorCode::kOk) {
    out_payload.clear();
    return err;
  }
  if (out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodeHelloRequest(const std::vector<uint8_t>& payload,
                             HelloRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  uint8_t raw_channel = 0;
  uint8_t raw_arch = 0;
  HelloRequest msg;
  if (!reader.ReadU8(raw_channel) || !reader.ReadU8(raw_arch) ||
      !reader.ReadU16(msg.protocol_major) || !reader.ReadU16(msg.min_minor) ||
      !reader.ReadU16(msg.max_minor) || !reader.ReadU64(msg.capabilities) ||
      !reader.ReadString(msg.client_name) || reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  if (!IsValidChannel(raw_channel) || !IsValidArch(raw_arch)) {
    return ErrorCode::kMalformedPayload;
  }
  msg.channel = static_cast<ChannelKind>(raw_channel);
  msg.client_arch = static_cast<ClientArch>(raw_arch);
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

ErrorCode EncodeHelloResponse(const HelloResponse& msg,
                              std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU16(msg.protocol_major);
  writer.WriteU16(msg.negotiated_minor);
  writer.WriteU64(msg.capabilities);
  const ErrorCode err = writer.WriteString(msg.server_instance_id);
  if (err != ErrorCode::kOk) {
    out_payload.clear();
    return err;
  }
  if (out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodeHelloResponse(const std::vector<uint8_t>& payload,
                              HelloResponse& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  HelloResponse msg;
  if (!reader.ReadU16(msg.protocol_major) ||
      !reader.ReadU16(msg.negotiated_minor) ||
      !reader.ReadU64(msg.capabilities) ||
      !reader.ReadString(msg.server_instance_id) || reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

ErrorCode EncodeErrorResponse(const ErrorResponse& msg,
                              std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU16(static_cast<uint16_t>(msg.code));
  const ErrorCode err = writer.WriteString(msg.detail);
  if (err != ErrorCode::kOk) {
    out_payload.clear();
    return err;
  }
  if (out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodeErrorResponse(const std::vector<uint8_t>& payload,
                              ErrorResponse& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  uint16_t raw_code = 0;
  ErrorResponse msg;
  if (!reader.ReadU16(raw_code) || !reader.ReadString(msg.detail) ||
      reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  msg.code = static_cast<ErrorCode>(raw_code);
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

ErrorCode EncodePingRequest(const PingRequest& msg,
                            std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.nonce);
  const ErrorCode err = writer.WriteString(msg.echo_tag);
  if (err != ErrorCode::kOk) {
    out_payload.clear();
    return err;
  }
  if (out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodePingRequest(const std::vector<uint8_t>& payload,
                            PingRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  PingRequest msg;
  if (!reader.ReadU64(msg.nonce) || !reader.ReadString(msg.echo_tag) ||
      reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

ErrorCode EncodePingResponse(const PingResponse& msg,
                             std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.nonce);
  ErrorCode err = writer.WriteString(msg.echo_tag);
  if (err != ErrorCode::kOk) {
    out_payload.clear();
    return err;
  }
  err = writer.WriteString(msg.server_instance_id);
  if (err != ErrorCode::kOk) {
    out_payload.clear();
    return err;
  }
  if (out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodePingResponse(const std::vector<uint8_t>& payload,
                             PingResponse& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  PingResponse msg;
  if (!reader.ReadU64(msg.nonce) || !reader.ReadString(msg.echo_tag) ||
      !reader.ReadString(msg.server_instance_id) || reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

}  // namespace suzu::win::protocol
