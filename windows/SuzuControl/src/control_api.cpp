#define SUZU_WIN_CONTROL_EXPORTS
#include <suzu/win/control/control_api.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/frame.h>
#include <suzu/win/protocol/messages.h>
#include <suzu/win/transport/pipe_client.h>
#include <suzu/win/transport/pipe_endpoint.h>

namespace {

using namespace suzu::win::protocol;
using namespace suzu::win::transport;

char* DupString(const std::string& s) {
  if (s.empty()) {
    return nullptr;
  }
  char* buf = static_cast<char*>(std::malloc(s.size() + 1));
  if (buf == nullptr) {
    return nullptr;
  }
  std::memcpy(buf, s.data(), s.size());
  buf[s.size()] = '\0';
  return buf;
}

int32_t MapTransportStatus(TransportStatus status) {
  switch (status) {
    case TransportStatus::kOk:
      return SUZU_CONTROL_OK;
    case TransportStatus::kInvalidArgument:
      return SUZU_CONTROL_INVALID_ARGUMENT;
    case TransportStatus::kConnectFailed:
      return SUZU_CONTROL_CONNECT_FAILED;
    case TransportStatus::kTimeout:
      return SUZU_CONTROL_TIMEOUT;
    case TransportStatus::kDisconnected:
      return SUZU_CONTROL_DISCONNECTED;
    case TransportStatus::kAccessDenied:
      return SUZU_CONTROL_UNAUTHORIZED;
    case TransportStatus::kProtocolError:
      return SUZU_CONTROL_PROTOCOL_ERROR;
    case TransportStatus::kIoError:
      return SUZU_CONTROL_INTERNAL_ERROR;
  }
  return SUZU_CONTROL_INTERNAL_ERROR;
}

int32_t MapProtocolError(ErrorCode code) {
  switch (code) {
    case ErrorCode::kOk:
      return SUZU_CONTROL_OK;
    case ErrorCode::kVersionMismatch:
      return SUZU_CONTROL_VERSION_MISMATCH;
    case ErrorCode::kUnauthorized:
      return SUZU_CONTROL_UNAUTHORIZED;
    default:
      return SUZU_CONTROL_PROTOCOL_ERROR;
  }
}

}  // namespace

constexpr uint32_t kNotFoundGraceMs = 300;

extern "C" {

uint32_t suzu_win_control_abi_version(void) {
  return SUZU_WIN_CONTROL_ABI_VERSION;
}

void suzu_win_control_free_string(char* str) { std::free(str); }

int32_t suzu_win_control_ping(const char* pipe_name_utf8,
                              uint32_t timeout_ms,
                              uint64_t nonce,
                              SuzuControlPingResult* out_result) {
  if (out_result == nullptr ||
      out_result->struct_size != sizeof(SuzuControlPingResult)) {
    return SUZU_CONTROL_INVALID_ARGUMENT;
  }

  out_result->protocol_major = 0;
  out_result->negotiated_minor = 0;
  out_result->capabilities = 0;
  out_result->echoed_nonce = 0;
  out_result->server_instance_id = nullptr;
  out_result->error_detail = nullptr;

  try {
    std::wstring pipe_name;
    if (pipe_name_utf8 != nullptr && pipe_name_utf8[0] != '\0') {
      if (!Utf8ToWide(pipe_name_utf8, pipe_name)) {
        return SUZU_CONTROL_INVALID_ARGUMENT;
      }
    } else {
      pipe_name = BuildDefaultControlPipeName();
    }

    const uint32_t eff_timeout = timeout_ms == 0 ? 3000u : timeout_ms;

    PipeClient client;
    // 服务没在运行时 300 ms 内就报连不上，不空等满超时（设置程序会自己拉起服务再试）
    TransportStatus ts = client.Connect(pipe_name, eff_timeout, kNotFoundGraceMs);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    // 1. Control-channel Hello.
    HelloRequest hello;
    hello.channel = ChannelKind::kControl;
    hello.client_arch = ClientArch::kX64;
    hello.protocol_major = kProtocolMajorV1;
    hello.min_minor = kProtocolMinorV0;
    hello.max_minor = kProtocolMinorV2;
    hello.capabilities = kCapPing | kCapControlStatus | kCapControlManage;
    hello.client_name = "SuzuControl";

    std::vector<uint8_t> payload;
    if (EncodeHelloRequest(hello, payload) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    ts = client.SendFrame(static_cast<uint16_t>(MessageType::kHelloRequest), 1,
                          payload, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    Frame reply;
    ts = client.RecvFrame(reply, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }
    if (reply.header.request_id != 1) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    if (reply.header.message_type ==
        static_cast<uint16_t>(MessageType::kErrorResponse)) {
      ErrorResponse err;
      if (DecodeErrorResponse(reply.payload, err) == ErrorCode::kOk) {
        out_result->error_detail = DupString(err.detail);
        return MapProtocolError(err.code);
      }
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    if (reply.header.message_type !=
        static_cast<uint16_t>(MessageType::kHelloResponse)) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    HelloResponse hello_resp;
    if (DecodeHelloResponse(reply.payload, hello_resp) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    // 2. Ping round-trip.
    PingRequest ping{nonce, "control-ping"};
    if (EncodePingRequest(ping, payload) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    ts = client.SendFrame(static_cast<uint16_t>(MessageType::kPingRequest), 2,
                          payload, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    ts = client.RecvFrame(reply, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }
    if (reply.header.request_id != 2 ||
        reply.header.message_type !=
            static_cast<uint16_t>(MessageType::kPingResponse)) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    PingResponse ping_resp;
    if (DecodePingResponse(reply.payload, ping_resp) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    out_result->protocol_major = hello_resp.protocol_major;
    out_result->negotiated_minor = hello_resp.negotiated_minor;
    out_result->capabilities = hello_resp.capabilities;
    out_result->echoed_nonce = ping_resp.nonce;
    out_result->server_instance_id = DupString(ping_resp.server_instance_id);
    return SUZU_CONTROL_OK;
  } catch (...) {
    return SUZU_CONTROL_INTERNAL_ERROR;
  }
}

int32_t suzu_win_control_invoke(const char* pipe_name_utf8,
                                uint32_t timeout_ms,
                                const char* action_utf8,
                                const char* payload_json_utf8,
                                SuzuControlInvokeResult* out_result) {
  if (out_result == nullptr ||
      out_result->struct_size != sizeof(SuzuControlInvokeResult) ||
      action_utf8 == nullptr || action_utf8[0] == '\0') {
    return SUZU_CONTROL_INVALID_ARGUMENT;
  }

  out_result->action_status = 0;
  out_result->result_json = nullptr;
  out_result->error_detail = nullptr;

  try {
    std::wstring pipe_name;
    if (pipe_name_utf8 != nullptr && pipe_name_utf8[0] != '\0') {
      if (!Utf8ToWide(pipe_name_utf8, pipe_name)) {
        return SUZU_CONTROL_INVALID_ARGUMENT;
      }
    } else {
      pipe_name = BuildDefaultControlPipeName();
    }

    const uint32_t eff_timeout = timeout_ms == 0 ? 5000u : timeout_ms;

    PipeClient client;
    // 服务没在运行时 300 ms 内就报连不上，不空等满超时（设置程序会自己拉起服务再试）
    TransportStatus ts = client.Connect(pipe_name, eff_timeout, kNotFoundGraceMs);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    HelloRequest hello;
    hello.channel = ChannelKind::kControl;
    hello.client_arch = ClientArch::kX64;
    hello.protocol_major = kProtocolMajorV1;
    hello.min_minor = kProtocolMinorV0;
    hello.max_minor = kProtocolMinorV2;
    hello.capabilities = kCapPing | kCapControlStatus | kCapControlManage;
    hello.client_name = "SuzuControl";

    std::vector<uint8_t> payload;
    if (EncodeHelloRequest(hello, payload) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    ts = client.SendFrame(static_cast<uint16_t>(MessageType::kHelloRequest), 1,
                          payload, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    Frame reply;
    ts = client.RecvFrame(reply, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }
    if (reply.header.request_id != 1) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    if (reply.header.message_type ==
        static_cast<uint16_t>(MessageType::kErrorResponse)) {
      ErrorResponse err;
      if (DecodeErrorResponse(reply.payload, err) == ErrorCode::kOk) {
        out_result->error_detail = DupString(err.detail);
        return MapProtocolError(err.code);
      }
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    if (reply.header.message_type !=
        static_cast<uint16_t>(MessageType::kHelloResponse)) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    HelloResponse hello_resp;
    if (DecodeHelloResponse(reply.payload, hello_resp) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    ControlRequest req;
    req.action = action_utf8;
    req.payload_json = payload_json_utf8 ? payload_json_utf8 : "{}";
    if (EncodeControlRequest(req, payload) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    ts = client.SendFrame(static_cast<uint16_t>(MessageType::kControlRequest),
                          2, payload, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    ts = client.RecvFrame(reply, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }
    if (reply.header.request_id != 2) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    if (reply.header.message_type ==
        static_cast<uint16_t>(MessageType::kErrorResponse)) {
      ErrorResponse err;
      if (DecodeErrorResponse(reply.payload, err) == ErrorCode::kOk) {
        out_result->error_detail = DupString(err.detail);
        return MapProtocolError(err.code);
      }
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    if (reply.header.message_type !=
        static_cast<uint16_t>(MessageType::kControlResponse)) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    ControlResponse ctrl_resp;
    if (DecodeControlResponse(reply.payload, ctrl_resp) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    out_result->action_status = ctrl_resp.status_code;
    out_result->result_json = DupString(ctrl_resp.result_json);
    return SUZU_CONTROL_OK;
  } catch (...) {
    return SUZU_CONTROL_INTERNAL_ERROR;
  }
}

}  // extern "C"
