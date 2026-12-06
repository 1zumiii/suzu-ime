#include "ipc_session_client.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <vector>

#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/frame.h>
#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::tip {

namespace {

using namespace suzu::win::protocol;
using namespace suzu::win::transport;

ClientArch CurrentTipArch() noexcept {
#if defined(_M_IX86) || defined(__i386__)
  return ClientArch::kX86;
#elif defined(_M_X64) || defined(__x86_64__)
  return ClientArch::kX64;
#elif defined(_M_ARM64) || defined(__aarch64__)
  return ClientArch::kArm64;
#else
  return ClientArch::kUnknown;
#endif
}

constexpr uint32_t kIpcTimeoutMs = 1500;
constexpr uint32_t kMinBackoffMs = 100;
constexpr uint32_t kMaxBackoffMs = 5000;

}  // namespace

IpcSessionClient::IpcSessionClient(std::wstring pipe_override)
    : pipe_override_(std::move(pipe_override)) {}

IpcSessionClient::~IpcSessionClient() { Disconnect(); }

uint64_t IpcSessionClient::NowMs() noexcept { return GetTickCount64(); }

uint32_t IpcSessionClient::AdvanceFocusGeneration() noexcept {
  ++focus_gen_;
  key_seq_ = 0;
  return focus_gen_;
}

uint32_t IpcSessionClient::NextRequestId() {
  if (next_req_id_ == 0 || next_req_id_ == 0xFFFFFFFFu) {
    // Request IDs are never reused within a connection; reconnect on exhaustion.
    Disconnect();
    next_req_id_ = 1;
  }
  return next_req_id_++;
}

void IpcSessionClient::Disconnect() {
  if (pipe_.IsConnected() && session_id_ != 0) {
    std::vector<uint8_t> payload;
    if (EncodeDestroySessionRequest(DestroySessionRequest{session_id_},
                                    payload) == ErrorCode::kOk) {
      pipe_.SendFrame(static_cast<uint16_t>(MessageType::kDestroySessionRequest),
                      next_req_id_++, payload, 200);
    }
  }
  pipe_.Close();
  session_id_ = 0;
  next_req_id_ = 1;
}

void IpcSessionClient::HandleTransportFailure(uint64_t now_ms) {
  pipe_.Close();
  session_id_ = 0;
  next_req_id_ = 1;
  next_retry_ms_ = now_ms + backoff_ms_;
  backoff_ms_ = std::min(backoff_ms_ * 2u, kMaxBackoffMs);
}

bool IpcSessionClient::EnsureSession(uint64_t now_ms) {
  if (pipe_.IsConnected() && session_id_ != 0) {
    return true;
  }
  if (now_ms < next_retry_ms_) {
    return false;
  }

  pipe_.Close();
  session_id_ = 0;
  next_req_id_ = 1;

  const std::wstring target = pipe_override_.empty()
                                  ? BuildDefaultInputPipeName()
                                  : pipe_override_;
  if (target.empty()) {
    HandleTransportFailure(now_ms);
    return false;
  }

  if (pipe_.Connect(target, 300) != TransportStatus::kOk) {
    HandleTransportFailure(now_ms);
    return false;
  }

  // 1. Hello handshake (v1.1 with kCapInputSession).
  HelloRequest hello;
  hello.channel = ChannelKind::kInput;
  hello.client_arch = CurrentTipArch();
  hello.protocol_major = kProtocolMajorV1;
  hello.min_minor = kProtocolMinorV1;
  hello.max_minor = kProtocolMinorV1;
  hello.capabilities = kCapPing | kCapInputSession;
  hello.client_name = "SuzuTIP";

  std::vector<uint8_t> payload;
  if (EncodeHelloRequest(hello, payload) != ErrorCode::kOk) {
    HandleTransportFailure(now_ms);
    return false;
  }
  const uint32_t hello_req_id = NextRequestId();
  if (pipe_.SendFrame(static_cast<uint16_t>(MessageType::kHelloRequest),
                      hello_req_id, payload, kIpcTimeoutMs) !=
      TransportStatus::kOk) {
    HandleTransportFailure(now_ms);
    return false;
  }
  Frame reply;
  if (pipe_.RecvFrame(reply, kIpcTimeoutMs) != TransportStatus::kOk ||
      reply.header.request_id != hello_req_id ||
      reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kHelloResponse)) {
    HandleTransportFailure(now_ms);
    return false;
  }
  HelloResponse hello_resp;
  if (DecodeHelloResponse(reply.payload, hello_resp) != ErrorCode::kOk ||
      (hello_resp.capabilities & kCapInputSession) == 0) {
    HandleTransportFailure(now_ms);
    return false;
  }

  // 2. Create fresh session on the connected server instance.
  const uint32_t create_req_id = NextRequestId();
  if (pipe_.SendFrame(static_cast<uint16_t>(MessageType::kCreateSessionRequest),
                      create_req_id, {}, kIpcTimeoutMs) !=
      TransportStatus::kOk) {
    HandleTransportFailure(now_ms);
    return false;
  }
  if (pipe_.RecvFrame(reply, kIpcTimeoutMs) != TransportStatus::kOk ||
      reply.header.request_id != create_req_id ||
      reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kCreateSessionResponse)) {
    HandleTransportFailure(now_ms);
    return false;
  }
  CreateSessionResponse create_resp;
  if (DecodeCreateSessionResponse(reply.payload, create_resp) !=
          ErrorCode::kOk ||
      create_resp.session_id == 0) {
    HandleTransportFailure(now_ms);
    return false;
  }

  server_instance_id_ = hello_resp.server_instance_id;
  session_id_ = create_resp.session_id;
  backoff_ms_ = kMinBackoffMs;
  next_retry_ms_ = 0;
  return true;
}

bool IpcSessionClient::Activate(const std::string& app_id,
                                bool secure_input,
                                SnapshotResponse& out_snap) {
  const uint64_t now = NowMs();
  if (!EnsureSession(now)) {
    return false;
  }

  const uint32_t gen = focus_gen_;
  ActivateSessionRequest req;
  req.session_id = session_id_;
  req.focus_gen = gen;
  req.secure_input = secure_input;
  req.app_id = app_id;

  std::vector<uint8_t> payload;
  if (EncodeActivateSessionRequest(req, payload) != ErrorCode::kOk) {
    return false;
  }
  const uint32_t req_id = NextRequestId();
  if (pipe_.SendFrame(
          static_cast<uint16_t>(MessageType::kActivateSessionRequest), req_id,
          payload, kIpcTimeoutMs) != TransportStatus::kOk) {
    HandleTransportFailure(NowMs());
    return false;
  }
  Frame reply;
  if (pipe_.RecvFrame(reply, kIpcTimeoutMs) != TransportStatus::kOk ||
      reply.header.request_id != req_id ||
      reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kSnapshotResponse)) {
    HandleTransportFailure(NowMs());
    return false;
  }
  SnapshotResponse snap;
  if (DecodeSnapshotResponse(reply.payload, snap) != ErrorCode::kOk ||
      snap.focus_gen != focus_gen_) {
    return false;
  }
  out_snap = std::move(snap);
  return true;
}

bool IpcSessionClient::Deactivate(SnapshotResponse& out_snap) {
  if (!IsConnected()) {
    return false;
  }
  DeactivateSessionRequest req{session_id_, focus_gen_};
  std::vector<uint8_t> payload;
  if (EncodeDeactivateSessionRequest(req, payload) != ErrorCode::kOk) {
    return false;
  }
  const uint32_t req_id = NextRequestId();
  if (pipe_.SendFrame(
          static_cast<uint16_t>(MessageType::kDeactivateSessionRequest), req_id,
          payload, kIpcTimeoutMs) != TransportStatus::kOk) {
    HandleTransportFailure(NowMs());
    return false;
  }
  Frame reply;
  if (pipe_.RecvFrame(reply, kIpcTimeoutMs) != TransportStatus::kOk ||
      reply.header.request_id != req_id ||
      reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kSnapshotResponse)) {
    HandleTransportFailure(NowMs());
    return false;
  }
  return DecodeSnapshotResponse(reply.payload, out_snap) == ErrorCode::kOk;
}

bool IpcSessionClient::ProcessKey(int32_t keycode,
                                  int32_t modifiers,
                                  SnapshotResponse& out_snap) {
  const uint64_t now = NowMs();
  if (!EnsureSession(now)) {
    return false;
  }

  const uint32_t gen = focus_gen_;
  const uint32_t seq = ++key_seq_;
  ProcessKeyRequest req{session_id_, gen, seq, keycode, modifiers};
  std::vector<uint8_t> payload;
  if (EncodeProcessKeyRequest(req, payload) != ErrorCode::kOk) {
    return false;
  }
  const uint32_t req_id = NextRequestId();
  if (pipe_.SendFrame(static_cast<uint16_t>(MessageType::kProcessKeyRequest),
                      req_id, payload, kIpcTimeoutMs) != TransportStatus::kOk) {
    // Do NOT replay unacknowledged side-effecting keystrokes.
    HandleTransportFailure(NowMs());
    return false;
  }
  Frame reply;
  if (pipe_.RecvFrame(reply, kIpcTimeoutMs) != TransportStatus::kOk ||
      reply.header.request_id != req_id ||
      reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kSnapshotResponse)) {
    HandleTransportFailure(NowMs());
    return false;
  }
  SnapshotResponse snap;
  if (DecodeSnapshotResponse(reply.payload, snap) != ErrorCode::kOk) {
    return false;
  }
  // Discard stale responses if focus changed while waiting.
  if (snap.focus_gen != focus_gen_ || snap.key_seq != seq) {
    return false;
  }
  out_snap = std::move(snap);
  return true;
}

bool IpcSessionClient::SendCommand(int32_t command,
                                   int32_t arg,
                                   SnapshotResponse& out_snap) {
  if (!IsConnected()) {
    return false;
  }
  const uint32_t gen = focus_gen_;
  const uint32_t seq = ++key_seq_;
  CommandRequest req{session_id_, gen, seq, command, arg};
  std::vector<uint8_t> payload;
  if (EncodeCommandRequest(req, payload) != ErrorCode::kOk) {
    return false;
  }
  const uint32_t req_id = NextRequestId();
  if (pipe_.SendFrame(static_cast<uint16_t>(MessageType::kCommandRequest),
                      req_id, payload, kIpcTimeoutMs) != TransportStatus::kOk) {
    HandleTransportFailure(NowMs());
    return false;
  }
  Frame reply;
  if (pipe_.RecvFrame(reply, kIpcTimeoutMs) != TransportStatus::kOk ||
      reply.header.request_id != req_id ||
      reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kSnapshotResponse)) {
    HandleTransportFailure(NowMs());
    return false;
  }
  SnapshotResponse snap;
  if (DecodeSnapshotResponse(reply.payload, snap) != ErrorCode::kOk ||
      snap.focus_gen != focus_gen_) {
    return false;
  }
  out_snap = std::move(snap);
  return true;
}

bool IpcSessionClient::SetHostContext(int32_t source,
                                      bool secure_input,
                                      const std::string& text_before_cursor) {
  if (!IsConnected()) {
    return false;
  }
  SetHostContextRequest req;
  req.session_id = session_id_;
  req.focus_gen = focus_gen_;
  req.generation = ++context_gen_;
  req.source = secure_input ? 0 : source;
  req.secure_input = secure_input;
  req.text_before_cursor = secure_input ? std::string() : text_before_cursor;

  std::vector<uint8_t> payload;
  if (EncodeSetHostContextRequest(req, payload) != ErrorCode::kOk) {
    return false;
  }
  const uint32_t req_id = NextRequestId();
  if (pipe_.SendFrame(
          static_cast<uint16_t>(MessageType::kSetHostContextRequest), req_id,
          payload, kIpcTimeoutMs) != TransportStatus::kOk) {
    HandleTransportFailure(NowMs());
    return false;
  }
  Frame reply;
  if (pipe_.RecvFrame(reply, kIpcTimeoutMs) != TransportStatus::kOk ||
      reply.header.request_id != req_id ||
      reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kAckResponse)) {
    HandleTransportFailure(NowMs());
    return false;
  }
  return true;
}

}  // namespace suzu::win::tip
