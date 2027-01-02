#include <suzu/win/protocol/messages.h>

#include <algorithm>

#include "wire_codec.h"

namespace suzu::win::protocol {

namespace {

bool IsValidChannel(uint8_t raw) noexcept {
  return raw == static_cast<uint8_t>(ChannelKind::kInput) ||
         raw == static_cast<uint8_t>(ChannelKind::kControl) ||
         raw == static_cast<uint8_t>(ChannelKind::kMenu);
}

bool IsValidAiState(uint8_t raw) noexcept {
  return raw <= static_cast<uint8_t>(InputMenuAiState::kTrippedStalled);
}

bool IsValidMenuCommand(uint16_t raw) noexcept {
  return raw >= static_cast<uint16_t>(InputMenuCommand::kSetAsciiModeOn) &&
         raw <= static_cast<uint16_t>(InputMenuCommand::kOpenUserDir);
}

bool IsValidMenuExecStatus(uint8_t raw) noexcept {
  return raw <= static_cast<uint8_t>(InputMenuExecStatus::kRejected);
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

  const uint64_t server_caps =
      (request.channel == ChannelKind::kControl)
          ? policy.control_capabilities
          : (request.channel == ChannelKind::kMenu)
                ? policy.menu_capabilities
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

ErrorCode EncodeCreateSessionResponse(const CreateSessionResponse& msg,
                                      std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.session_id);
  return ErrorCode::kOk;
}

ErrorCode DecodeCreateSessionResponse(const std::vector<uint8_t>& payload,
                                      CreateSessionResponse& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  CreateSessionResponse msg;
  if (!reader.ReadU64(msg.session_id) || reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = msg;
  return ErrorCode::kOk;
}

ErrorCode EncodeDestroySessionRequest(const DestroySessionRequest& msg,
                                      std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.session_id);
  return ErrorCode::kOk;
}

ErrorCode DecodeDestroySessionRequest(const std::vector<uint8_t>& payload,
                                      DestroySessionRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  DestroySessionRequest msg;
  if (!reader.ReadU64(msg.session_id) || reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = msg;
  return ErrorCode::kOk;
}

ErrorCode EncodeActivateSessionRequest(const ActivateSessionRequest& msg,
                                       std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.session_id);
  writer.WriteU32(msg.focus_gen);
  writer.WriteU8(msg.secure_input ? 1 : 0);
  const ErrorCode err = writer.WriteString(msg.app_id);
  if (err != ErrorCode::kOk || out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return err != ErrorCode::kOk ? err : ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodeActivateSessionRequest(const std::vector<uint8_t>& payload,
                                       ActivateSessionRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  ActivateSessionRequest msg;
  uint8_t sec = 0;
  if (!reader.ReadU64(msg.session_id) || !reader.ReadU32(msg.focus_gen) ||
      !reader.ReadU8(sec) || !reader.ReadString(msg.app_id) ||
      reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  msg.secure_input = (sec != 0);
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

ErrorCode EncodeDeactivateSessionRequest(const DeactivateSessionRequest& msg,
                                         std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.session_id);
  writer.WriteU32(msg.focus_gen);
  return ErrorCode::kOk;
}

ErrorCode DecodeDeactivateSessionRequest(const std::vector<uint8_t>& payload,
                                         DeactivateSessionRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  DeactivateSessionRequest msg;
  if (!reader.ReadU64(msg.session_id) || !reader.ReadU32(msg.focus_gen) ||
      reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = msg;
  return ErrorCode::kOk;
}

ErrorCode EncodeProcessKeyRequest(const ProcessKeyRequest& msg,
                                  std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.session_id);
  writer.WriteU32(msg.focus_gen);
  writer.WriteU32(msg.key_seq);
  writer.WriteU32(static_cast<uint32_t>(msg.keycode));
  writer.WriteU32(static_cast<uint32_t>(msg.modifiers));
  if (msg.host_edit != 0 || msg.late_ms != 0) {
    writer.WriteU32(static_cast<uint32_t>(msg.host_edit));
  }
  if (msg.late_ms != 0) writer.WriteU32(static_cast<uint32_t>(msg.late_ms));
  return ErrorCode::kOk;
}

ErrorCode DecodeProcessKeyRequest(const std::vector<uint8_t>& payload,
                                  ProcessKeyRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  ProcessKeyRequest msg;
  uint32_t keycode = 0;
  uint32_t modifiers = 0;
  uint32_t host_edit = 0;
  uint32_t late_ms = 0;
  if (!reader.ReadU64(msg.session_id) || !reader.ReadU32(msg.focus_gen) ||
      !reader.ReadU32(msg.key_seq) || !reader.ReadU32(keycode) ||
      !reader.ReadU32(modifiers) ||
      (reader.Remaining() != 0 && !reader.ReadU32(host_edit)) ||
      (reader.Remaining() != 0 && !reader.ReadU32(late_ms)) ||
      reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  msg.keycode = static_cast<int32_t>(keycode);
  msg.modifiers = static_cast<int32_t>(modifiers);
  msg.host_edit = static_cast<int32_t>(host_edit);
  msg.late_ms = static_cast<int32_t>(late_ms);
  out_msg = msg;
  return ErrorCode::kOk;
}

ErrorCode EncodeCommandRequest(const CommandRequest& msg,
                               std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.session_id);
  writer.WriteU32(msg.focus_gen);
  writer.WriteU32(msg.key_seq);
  writer.WriteU32(static_cast<uint32_t>(msg.command));
  writer.WriteU32(static_cast<uint32_t>(msg.arg));
  if (msg.host_edit != 0 || msg.page_token != 0) {
    writer.WriteU32(static_cast<uint32_t>(msg.host_edit));
  }
  if (msg.page_token != 0) writer.WriteU64(msg.page_token);
  return ErrorCode::kOk;
}

ErrorCode DecodeCommandRequest(const std::vector<uint8_t>& payload,
                               CommandRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  CommandRequest msg;
  uint32_t cmd = 0;
  uint32_t arg = 0;
  uint32_t host_edit = 0;
  if (!reader.ReadU64(msg.session_id) || !reader.ReadU32(msg.focus_gen) ||
      !reader.ReadU32(msg.key_seq) || !reader.ReadU32(cmd) ||
      !reader.ReadU32(arg) ||
      (reader.Remaining() != 0 && !reader.ReadU32(host_edit)) ||
      (reader.Remaining() != 0 && !reader.ReadU64(msg.page_token)) ||
      reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  msg.command = static_cast<int32_t>(cmd);
  msg.arg = static_cast<int32_t>(arg);
  msg.host_edit = static_cast<int32_t>(host_edit);
  out_msg = msg;
  return ErrorCode::kOk;
}

ErrorCode EncodeCommitResultRequest(const CommitResultRequest& msg,
                                    std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.session_id);
  writer.WriteU64(msg.commit_id);
  writer.WriteU8(msg.ok ? 1 : 0);
  return ErrorCode::kOk;
}

ErrorCode DecodeCommitResultRequest(const std::vector<uint8_t>& payload,
                                    CommitResultRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  CommitResultRequest msg;
  uint8_t ok = 0;
  if (!reader.ReadU64(msg.session_id) || !reader.ReadU64(msg.commit_id) ||
      !reader.ReadU8(ok) || reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  msg.ok = ok != 0;
  out_msg = msg;
  return ErrorCode::kOk;
}

ErrorCode EncodeSetHostContextRequest(const SetHostContextRequest& msg,
                                      std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.session_id);
  writer.WriteU32(msg.focus_gen);
  writer.WriteU64(msg.generation);
  writer.WriteU32(static_cast<uint32_t>(msg.source));
  writer.WriteU8(msg.secure_input ? 1 : 0);
  const ErrorCode err = writer.WriteString(msg.text_before_cursor);
  if (err != ErrorCode::kOk || out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return err != ErrorCode::kOk ? err : ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodeSetHostContextRequest(const std::vector<uint8_t>& payload,
                                      SetHostContextRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  SetHostContextRequest msg;
  uint32_t src = 0;
  uint8_t sec = 0;
  if (!reader.ReadU64(msg.session_id) || !reader.ReadU32(msg.focus_gen) ||
      !reader.ReadU64(msg.generation) || !reader.ReadU32(src) ||
      !reader.ReadU8(sec) || !reader.ReadString(msg.text_before_cursor) ||
      reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  msg.source = static_cast<int32_t>(src);
  msg.secure_input = (sec != 0);
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

ErrorCode EncodeCursorSwapRequest(const CursorSwapRequest& msg,
                                  std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU32(msg.cursor);
  const ErrorCode err = writer.WriteString(msg.text);
  if (err != ErrorCode::kOk || out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return err != ErrorCode::kOk ? err : ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodeCursorSwapRequest(const std::vector<uint8_t>& payload,
                                  CursorSwapRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  CursorSwapRequest msg;
  if (!reader.ReadU32(msg.cursor) || !reader.ReadString(msg.text) ||
      reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

ErrorCode EncodeCursorSwapResponse(const CursorSwapResponse& msg,
                                   std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  const ErrorCode err = writer.WriteString(msg.lines);
  if (err != ErrorCode::kOk || out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return err != ErrorCode::kOk ? err : ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodeCursorSwapResponse(const std::vector<uint8_t>& payload,
                                   CursorSwapResponse& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  CursorSwapResponse msg;
  if (!reader.ReadString(msg.lines) || reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

void EncodeVoiceRequest(const VoiceRequest& msg, std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter(out_payload).WriteU32(static_cast<uint32_t>(msg.action));
}

ErrorCode DecodeVoiceRequest(const std::vector<uint8_t>& payload, VoiceRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  uint32_t action = 0;
  if (!reader.ReadU32(action) || reader.Remaining() != 0 ||
      action > static_cast<uint32_t>(VoiceAction::kCancel)) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg.action = static_cast<VoiceAction>(action);
  return ErrorCode::kOk;
}

ErrorCode EncodeVoiceResponse(const VoiceResponse& msg, std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU32(msg.vk);
  writer.WriteU32(msg.mods);
  writer.WriteU32(msg.active);
  for (const std::string* text : {&msg.commit, &msg.partial, &msg.notice}) {
    const ErrorCode err = writer.WriteString(*text);
    if (err != ErrorCode::kOk) {
      out_payload.clear();
      return err;
    }
  }
  return ErrorCode::kOk;
}

ErrorCode DecodeVoiceResponse(const std::vector<uint8_t>& payload, VoiceResponse& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  VoiceResponse msg;
  if (!reader.ReadU32(msg.vk) || !reader.ReadU32(msg.mods) || !reader.ReadU32(msg.active) ||
      !reader.ReadString(msg.commit) || !reader.ReadString(msg.partial) ||
      !reader.ReadString(msg.notice) || reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

ErrorCode EncodeSnapshotResponse(const SnapshotResponse& msg,
                                 std::vector<uint8_t>& out_payload) {
  if (msg.candidates.size() > 256u) {
    return ErrorCode::kFrameTooLarge;
  }
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.session_id);
  writer.WriteU32(msg.focus_gen);
  writer.WriteU32(msg.key_seq);
  writer.WriteU64(msg.serial);
  writer.WriteU32(msg.changed);
  uint8_t flags = 0;
  if (msg.handled) flags |= 1u << 0;
  if (msg.composing) flags |= 1u << 1;
  if (msg.ascii_mode) flags |= 1u << 2;
  if (msg.is_last_page) flags |= 1u << 3;
  if (msg.english_focus_hint) flags |= 1u << 4;
  if (msg.english_idle_revert) flags |= 1u << 5;
  if (msg.ctrl_switch) flags |= 1u << 6;
  writer.WriteU8(flags);
  writer.WriteU32(static_cast<uint32_t>(msg.preedit_caret));
  writer.WriteU32(static_cast<uint32_t>(msg.preedit_sel_start));
  writer.WriteU32(static_cast<uint32_t>(msg.preedit_sel_end));
  writer.WriteU32(static_cast<uint32_t>(msg.highlighted));
  writer.WriteU32(msg.page_size);
  writer.WriteU32(msg.page_no);
  writer.WriteU32(static_cast<uint32_t>(msg.ai_state));
  if (writer.WriteString(msg.commit_text) != ErrorCode::kOk ||
      writer.WriteString(msg.preedit) != ErrorCode::kOk ||
      writer.WriteString(msg.schema_id) != ErrorCode::kOk ||
      writer.WriteString(msg.schema_name) != ErrorCode::kOk) {
    out_payload.clear();
    return ErrorCode::kFrameTooLarge;
  }
  writer.WriteU32(static_cast<uint32_t>(msg.candidates.size()));
  for (const auto& c : msg.candidates) {
    if (writer.WriteString(c.text) != ErrorCode::kOk ||
        writer.WriteString(c.comment) != ErrorCode::kOk ||
        writer.WriteString(c.label) != ErrorCode::kOk) {
      out_payload.clear();
      return ErrorCode::kFrameTooLarge;
    }
    writer.WriteU32(c.flags);
  }
  if (msg.page_token != 0 || msg.commit_id != 0) {
    writer.WriteU64(msg.page_token);
    writer.WriteU64(msg.commit_id);
  }
  if (out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodeSnapshotResponse(const std::vector<uint8_t>& payload,
                                 SnapshotResponse& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  SnapshotResponse msg;
  uint8_t flags = 0;
  uint32_t caret = 0, sel_s = 0, sel_e = 0, hl = 0, ai = 0, cand_count = 0;
  if (!reader.ReadU64(msg.session_id) || !reader.ReadU32(msg.focus_gen) ||
      !reader.ReadU32(msg.key_seq) || !reader.ReadU64(msg.serial) ||
      !reader.ReadU32(msg.changed) || !reader.ReadU8(flags) ||
      !reader.ReadU32(caret) || !reader.ReadU32(sel_s) ||
      !reader.ReadU32(sel_e) || !reader.ReadU32(hl) ||
      !reader.ReadU32(msg.page_size) || !reader.ReadU32(msg.page_no) ||
      !reader.ReadU32(ai) || !reader.ReadString(msg.commit_text) ||
      !reader.ReadString(msg.preedit) || !reader.ReadString(msg.schema_id) ||
      !reader.ReadString(msg.schema_name) || !reader.ReadU32(cand_count)) {
    return ErrorCode::kMalformedPayload;
  }
  if (cand_count > 256u) {
    return ErrorCode::kMalformedPayload;
  }
  msg.handled = (flags & (1u << 0)) != 0;
  msg.composing = (flags & (1u << 1)) != 0;
  msg.ascii_mode = (flags & (1u << 2)) != 0;
  msg.is_last_page = (flags & (1u << 3)) != 0;
  msg.english_focus_hint = (flags & (1u << 4)) != 0;
  msg.english_idle_revert = (flags & (1u << 5)) != 0;
  msg.ctrl_switch = (flags & (1u << 6)) != 0;
  msg.preedit_caret = static_cast<int32_t>(caret);
  msg.preedit_sel_start = static_cast<int32_t>(sel_s);
  msg.preedit_sel_end = static_cast<int32_t>(sel_e);
  msg.highlighted = static_cast<int32_t>(hl);
  msg.ai_state = static_cast<int32_t>(ai);
  msg.candidates.reserve(cand_count);
  for (uint32_t i = 0; i < cand_count; ++i) {
    CandidateItem item;
    if (!reader.ReadString(item.text) || !reader.ReadString(item.comment) ||
        !reader.ReadString(item.label) || !reader.ReadU32(item.flags)) {
      return ErrorCode::kMalformedPayload;
    }
    msg.candidates.push_back(std::move(item));
  }
  if (reader.Remaining() != 0 &&
      (!reader.ReadU64(msg.page_token) || !reader.ReadU64(msg.commit_id))) {
    return ErrorCode::kMalformedPayload;
  }
  if (reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

ErrorCode EncodeControlRequest(const ControlRequest& msg,
                               std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  ErrorCode err = writer.WriteString(msg.action);
  if (err == ErrorCode::kOk) {
    err = writer.WriteString(msg.payload_json);
  }
  if (err != ErrorCode::kOk || out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return err != ErrorCode::kOk ? err : ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodeControlRequest(const std::vector<uint8_t>& payload,
                               ControlRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  ControlRequest msg;
  if (!reader.ReadString(msg.action) || !reader.ReadString(msg.payload_json) ||
      reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

ErrorCode EncodeControlResponse(const ControlResponse& msg,
                                std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU32(msg.status_code);
  const ErrorCode err = writer.WriteString(msg.result_json);
  if (err != ErrorCode::kOk || out_payload.size() > kMaxFramePayloadSize) {
    out_payload.clear();
    return err != ErrorCode::kOk ? err : ErrorCode::kFrameTooLarge;
  }
  return ErrorCode::kOk;
}

ErrorCode DecodeControlResponse(const std::vector<uint8_t>& payload,
                                ControlResponse& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  ControlResponse msg;
  if (!reader.ReadU32(msg.status_code) || !reader.ReadString(msg.result_json) ||
      reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = std::move(msg);
  return ErrorCode::kOk;
}

ErrorCode EncodeGetInputMenuStateRequest(const GetInputMenuStateRequest& msg,
                                         std::vector<uint8_t>& out_payload) {
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.session_id);
  return ErrorCode::kOk;
}

ErrorCode DecodeGetInputMenuStateRequest(const std::vector<uint8_t>& payload,
                                         GetInputMenuStateRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  GetInputMenuStateRequest msg;
  if (!reader.ReadU64(msg.session_id) || reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  out_msg = msg;
  return ErrorCode::kOk;
}

ErrorCode EncodeInputMenuStateResponse(const InputMenuStateResponse& msg,
                                       std::vector<uint8_t>& out_payload) {
  if (!IsValidAiState(static_cast<uint8_t>(msg.ai_state)) ||
      (msg.allowed_actions & ~kMenuAllowAllMask) != 0) {
    out_payload.clear();
    return ErrorCode::kMalformedPayload;
  }
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  const uint8_t flags = (msg.has_session ? 1u << 0 : 0u) |
                        (msg.ascii_mode ? 1u << 1 : 0u) |
                        (msg.traditionalization ? 1u << 2 : 0u) |
                        (msg.ascii_punct ? 1u << 3 : 0u);
  writer.WriteU8(flags);
  writer.WriteU8(static_cast<uint8_t>(msg.ai_state));
  writer.WriteU32(msg.allowed_actions);
  return ErrorCode::kOk;
}

ErrorCode DecodeInputMenuStateResponse(const std::vector<uint8_t>& payload,
                                       InputMenuStateResponse& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  uint8_t flags = 0;
  uint8_t raw_ai = 0;
  uint32_t allowed = 0;
  if (!reader.ReadU8(flags) || !reader.ReadU8(raw_ai) ||
      !reader.ReadU32(allowed) || reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  if ((flags & ~0x0Fu) != 0 || !IsValidAiState(raw_ai) ||
      (allowed & ~kMenuAllowAllMask) != 0) {
    return ErrorCode::kMalformedPayload;
  }
  InputMenuStateResponse msg;
  msg.has_session = (flags & (1u << 0)) != 0;
  msg.ascii_mode = (flags & (1u << 1)) != 0;
  msg.traditionalization = (flags & (1u << 2)) != 0;
  msg.ascii_punct = (flags & (1u << 3)) != 0;
  msg.ai_state = static_cast<InputMenuAiState>(raw_ai);
  msg.allowed_actions = allowed;
  out_msg = msg;
  return ErrorCode::kOk;
}

ErrorCode EncodeExecuteInputMenuCommandRequest(
    const ExecuteInputMenuCommandRequest& msg,
    std::vector<uint8_t>& out_payload) {
  if (!IsValidMenuCommand(static_cast<uint16_t>(msg.command))) {
    out_payload.clear();
    return ErrorCode::kMalformedPayload;
  }
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU64(msg.session_id);
  writer.WriteU16(static_cast<uint16_t>(msg.command));
  return ErrorCode::kOk;
}

ErrorCode DecodeExecuteInputMenuCommandRequest(
    const std::vector<uint8_t>& payload,
    ExecuteInputMenuCommandRequest& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  uint64_t session_id = 0;
  uint16_t raw_cmd = 0;
  if (!reader.ReadU64(session_id) || !reader.ReadU16(raw_cmd) ||
      reader.Remaining() != 0 || !IsValidMenuCommand(raw_cmd)) {
    return ErrorCode::kMalformedPayload;
  }
  ExecuteInputMenuCommandRequest msg;
  msg.session_id = session_id;
  msg.command = static_cast<InputMenuCommand>(raw_cmd);
  out_msg = msg;
  return ErrorCode::kOk;
}

ErrorCode EncodeExecuteInputMenuCommandResponse(
    const ExecuteInputMenuCommandResponse& msg,
    std::vector<uint8_t>& out_payload) {
  if (!IsValidMenuExecStatus(static_cast<uint8_t>(msg.status))) {
    out_payload.clear();
    return ErrorCode::kMalformedPayload;
  }
  out_payload.clear();
  detail::WireWriter writer(out_payload);
  writer.WriteU8(static_cast<uint8_t>(msg.status));
  const uint8_t flags = (msg.has_ascii_mode ? 1u << 0 : 0u) |
                        (msg.ascii_mode ? 1u << 1 : 0u) |
                        (msg.composing ? 1u << 2 : 0u);
  writer.WriteU8(flags);
  return ErrorCode::kOk;
}

ErrorCode DecodeExecuteInputMenuCommandResponse(
    const std::vector<uint8_t>& payload,
    ExecuteInputMenuCommandResponse& out_msg) {
  detail::WireReader reader(payload.data(), payload.size());
  uint8_t raw_status = 0;
  uint8_t flags = 0;
  if (!reader.ReadU8(raw_status) || !reader.ReadU8(flags) ||
      reader.Remaining() != 0) {
    return ErrorCode::kMalformedPayload;
  }
  if (!IsValidMenuExecStatus(raw_status) || (flags & ~0x07u) != 0) {
    return ErrorCode::kMalformedPayload;
  }
  ExecuteInputMenuCommandResponse msg;
  msg.status = static_cast<InputMenuExecStatus>(raw_status);
  msg.has_ascii_mode = (flags & (1u << 0)) != 0;
  msg.ascii_mode = (flags & (1u << 1)) != 0;
  msg.composing = (flags & (1u << 2)) != 0;
  out_msg = msg;
  return ErrorCode::kOk;
}

}  // namespace suzu::win::protocol
