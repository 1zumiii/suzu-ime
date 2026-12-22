#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <iostream>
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

ClientArch CurrentArch() {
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

const char* ArchName() {
#if defined(_M_IX86) || defined(__i386__)
  return "x86";
#elif defined(_M_X64) || defined(__x86_64__)
  return "x64";
#else
  return "unknown";
#endif
}

int DoHello(PipeClient& client,
            ChannelKind channel,
            bool split_writes,
            HelloResponse& out_resp,
            uint64_t extra_caps = 0) {
  HelloRequest hello;
  hello.channel = channel;
  hello.client_arch = CurrentArch();
  hello.protocol_major = kProtocolMajorV1;
  hello.min_minor = kProtocolMinorV0;
  hello.max_minor = kProtocolMinorV1;
  hello.capabilities = kCapPing | kCapInputSession | extra_caps;
  hello.client_name = std::string("win_ipc_client_") + ArchName();

  std::vector<uint8_t> payload;
  if (EncodeHelloRequest(hello, payload) != ErrorCode::kOk) return 2;

  if (split_writes) {
    std::vector<uint8_t> wire;
    if (EncodeFrame(static_cast<uint16_t>(MessageType::kHelloRequest), 1,
                    payload, wire) != ErrorCode::kOk) {
      return 2;
    }
    const size_t split1 = 7;
    const size_t split2 = 16;
    if (client.SendRaw(wire.data(), split1, 2000) != TransportStatus::kOk ||
        client.SendRaw(wire.data() + split1, split2 - split1, 2000) !=
            TransportStatus::kOk ||
        client.SendRaw(wire.data() + split2, wire.size() - split2, 2000) !=
            TransportStatus::kOk) {
      return 3;
    }
  } else {
    if (client.SendFrame(static_cast<uint16_t>(MessageType::kHelloRequest), 1,
                         payload, 2000) != TransportStatus::kOk) {
      return 3;
    }
  }

  Frame reply;
  if (client.RecvFrame(reply, 2000) != TransportStatus::kOk) return 4;
  if (reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kHelloResponse) ||
      reply.header.request_id != 1) {
    return 5;
  }
  if (DecodeHelloResponse(reply.payload, out_resp) != ErrorCode::kOk) return 6;
  return 0;
}

int TestHandshakeAndPing(const std::wstring& pipe_name,
                         bool split_writes,
                         std::string& out_instance_id) {
  PipeClient client;
  if (client.Connect(pipe_name, 3000) != TransportStatus::kOk) {
    std::cerr << "[" << ArchName() << "] connect failed\n";
    return 1;
  }

  HelloResponse hello_resp;
  if (int rc = DoHello(client, ChannelKind::kInput, split_writes, hello_resp);
      rc != 0) {
    return rc;
  }
  out_instance_id = hello_resp.server_instance_id;

  PingRequest ping{0xCAFEBABE12345678ull, std::string("ping-") + ArchName()};
  std::vector<uint8_t> payload;
  if (EncodePingRequest(ping, payload) != ErrorCode::kOk) return 7;
  if (client.SendFrame(static_cast<uint16_t>(MessageType::kPingRequest), 2,
                       payload, 2000) != TransportStatus::kOk) {
    return 8;
  }
  Frame reply;
  if (client.RecvFrame(reply, 2000) != TransportStatus::kOk) return 9;
  if (reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kPingResponse) ||
      reply.header.request_id != 2) {
    return 10;
  }
  PingResponse ping_resp;
  if (DecodePingResponse(reply.payload, ping_resp) != ErrorCode::kOk) return 11;
  if (ping_resp.nonce != ping.nonce || ping_resp.echo_tag != ping.echo_tag ||
      ping_resp.server_instance_id != out_instance_id) {
    return 12;
  }
  return 0;
}

int TestWrongChannelRejected(const std::wstring& pipe_name,
                             ChannelKind wrong_channel) {
  PipeClient client;
  if (client.Connect(pipe_name, 3000) != TransportStatus::kOk) return 1;

  HelloRequest hello;
  hello.channel = wrong_channel;
  hello.client_arch = CurrentArch();
  hello.protocol_major = kProtocolMajorV1;
  hello.min_minor = kProtocolMinorV0;
  hello.max_minor = kProtocolMinorV0;
  hello.client_name = "wrong_channel";

  std::vector<uint8_t> payload;
  if (EncodeHelloRequest(hello, payload) != ErrorCode::kOk) return 2;
  if (client.SendFrame(static_cast<uint16_t>(MessageType::kHelloRequest), 1,
                       payload, 2000) != TransportStatus::kOk) {
    return 3;
  }

  Frame reply;
  if (client.RecvFrame(reply, 2000) != TransportStatus::kOk) return 4;
  if (reply.header.message_type !=
      static_cast<uint16_t>(MessageType::kErrorResponse)) {
    return 5;
  }
  ErrorResponse err;
  if (DecodeErrorResponse(reply.payload, err) != ErrorCode::kOk) return 6;
  return err.code == ErrorCode::kUnauthorized ? 0 : 7;
}

int TestControlEndpointRejectsForeignExe(const std::wstring& control_pipe) {
  PipeClient client;
  const TransportStatus conn_st = client.Connect(control_pipe, 3000);
  if (conn_st == TransportStatus::kAccessDenied ||
      conn_st == TransportStatus::kDisconnected) {
    return 0;
  }
  if (conn_st != TransportStatus::kOk) {
    return 1;
  }

  HelloRequest hello;
  hello.channel = ChannelKind::kControl;
  hello.client_arch = CurrentArch();
  hello.protocol_major = kProtocolMajorV1;
  hello.min_minor = kProtocolMinorV0;
  hello.max_minor = kProtocolMinorV2;
  hello.capabilities = kCapPing | kCapControlStatus;
  hello.client_name = "foreign_control_probe";

  std::vector<uint8_t> payload;
  if (EncodeHelloRequest(hello, payload) != ErrorCode::kOk) return 2;

  const TransportStatus send_st = client.SendFrame(
      static_cast<uint16_t>(MessageType::kHelloRequest), 1, payload, 2000);
  if (send_st == TransportStatus::kDisconnected ||
      send_st == TransportStatus::kAccessDenied ||
      send_st == TransportStatus::kIoError) {
    return 0;
  }
  if (send_st != TransportStatus::kOk) return 3;

  Frame reply;
  const TransportStatus recv_st = client.RecvFrame(reply, 2000);
  if (recv_st == TransportStatus::kDisconnected ||
      recv_st == TransportStatus::kAccessDenied ||
      recv_st == TransportStatus::kIoError) {
    return 0;
  }
  if (recv_st != TransportStatus::kOk) return 4;
  if (reply.header.message_type ==
      static_cast<uint16_t>(MessageType::kErrorResponse)) {
    ErrorResponse err;
    if (DecodeErrorResponse(reply.payload, err) == ErrorCode::kOk &&
        err.code == ErrorCode::kUnauthorized) {
      return 0;
    }
  }
  // Control endpoint MUST NOT accept HelloResponse from win_ipc_client.exe!
  return 5;
}

int TestVersionMismatch(const std::wstring& pipe_name) {
  PipeClient client;
  if (client.Connect(pipe_name, 3000) != TransportStatus::kOk) return 1;

  HelloRequest bad_hello;
  bad_hello.channel = ChannelKind::kInput;
  bad_hello.client_arch = CurrentArch();
  bad_hello.protocol_major = 99;
  bad_hello.min_minor = 0;
  bad_hello.max_minor = 0;
  bad_hello.client_name = "bad_ver";

  std::vector<uint8_t> payload;
  if (EncodeHelloRequest(bad_hello, payload) != ErrorCode::kOk) return 2;
  if (client.SendFrame(static_cast<uint16_t>(MessageType::kHelloRequest), 1,
                       payload, 2000) != TransportStatus::kOk) {
    return 3;
  }

  Frame reply;
  if (client.RecvFrame(reply, 2000) != TransportStatus::kOk) return 4;
  if (reply.header.message_type !=
      static_cast<uint16_t>(MessageType::kErrorResponse)) {
    return 5;
  }
  ErrorResponse err;
  if (DecodeErrorResponse(reply.payload, err) != ErrorCode::kOk) return 6;
  return err.code == ErrorCode::kVersionMismatch ? 0 : 7;
}

int TestRejectBeforeHello(const std::wstring& pipe_name) {
  PipeClient client;
  if (client.Connect(pipe_name, 3000) != TransportStatus::kOk) return 1;

  PingRequest ping{123, "early"};
  std::vector<uint8_t> payload;
  if (EncodePingRequest(ping, payload) != ErrorCode::kOk) return 2;
  if (client.SendFrame(static_cast<uint16_t>(MessageType::kPingRequest), 1,
                       payload, 2000) != TransportStatus::kOk) {
    return 3;
  }

  Frame reply;
  if (client.RecvFrame(reply, 2000) != TransportStatus::kOk) return 4;
  if (reply.header.message_type !=
      static_cast<uint16_t>(MessageType::kErrorResponse)) {
    return 5;
  }
  ErrorResponse err;
  if (DecodeErrorResponse(reply.payload, err) != ErrorCode::kOk) return 6;
  return err.code == ErrorCode::kUnauthorized ? 0 : 7;
}

int TestTruncatedFrameDisconnect(const std::wstring& pipe_name) {
  PipeClient client;
  if (client.Connect(pipe_name, 3000) != TransportStatus::kOk) return 1;

  const uint8_t partial[6] = {'S', 'Z', 'P', '1', 0x01, 0x00};
  if (client.SendRaw(partial, sizeof(partial), 1000) != TransportStatus::kOk) {
    return 2;
  }
  client.Close();
  return 0;
}

int TestConnectMissingPipe() {
  PipeClient client;
  const TransportStatus st =
      client.Connect(L"\\\\.\\pipe\\Suzu.NonExistent.TestPipe.999999", 150);
  return (st == TransportStatus::kConnectFailed || st == TransportStatus::kTimeout)
             ? 0
             : 1;
}

int RunHoldIdleMode(const std::wstring& pipe_name,
                    const std::wstring& connected_event_name) {
  PipeClient client;
  if (client.Connect(pipe_name, 3000) != TransportStatus::kOk) return 1;
  HelloResponse resp;
  if (DoHello(client, ChannelKind::kInput, false, resp) != 0) return 2;

  HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, connected_event_name.c_str());
  if (ev != nullptr) {
    SetEvent(ev);
    CloseHandle(ev);
  }

  // Wait for server shutdown to disconnect us cleanly.
  Frame frame;
  const TransportStatus st = client.RecvFrame(frame, 5000);
  if (st != TransportStatus::kDisconnected) {
    std::cerr << "[" << ArchName() << "] hold-idle expected disconnect, got "
              << TransportStatusName(st) << "\n";
    return 3;
  }
  return 0;
}

int RunExpectRecvTimeoutMode(const std::wstring& pipe_name) {
  PipeClient client;
  if (client.Connect(pipe_name, 3000) != TransportStatus::kOk) return 1;
  HelloResponse resp;
  if (DoHello(client, ChannelKind::kInput, false, resp) != 0) return 2;

  PingRequest ping{42, "stall"};
  std::vector<uint8_t> payload;
  if (EncodePingRequest(ping, payload) != ErrorCode::kOk) return 3;
  if (client.SendFrame(static_cast<uint16_t>(MessageType::kPingRequest), 2,
                       payload, 2000) != TransportStatus::kOk) {
    return 4;
  }

  Frame frame;
  const TransportStatus st = client.RecvFrame(frame, 300);
  if (st != TransportStatus::kTimeout) {
    std::cerr << "[" << ArchName() << "] expected kTimeout, got "
              << TransportStatusName(st) << "\n";
    return 5;
  }
  // Verify client closed the stream on timeout so no misaligned reuse occurs.
  if (client.IsConnected()) {
    std::cerr << "[" << ArchName()
              << "] client remained connected after recv timeout\n";
    return 6;
  }
  return 0;
}

int RunDesktopInputSuite(const std::wstring& pipe_name) {
  PipeClient client;
  if (client.Connect(pipe_name, 3000) != TransportStatus::kOk) {
    std::cerr << "[" << ArchName() << "] desktop-input connect failed\n";
    return 1;
  }
  HelloResponse hello_resp;
  if (int rc = DoHello(client, ChannelKind::kInput, false, hello_resp); rc != 0) {
    return 10 + rc;
  }
  if (hello_resp.negotiated_minor < kProtocolMinorV1 ||
      (hello_resp.capabilities & kCapInputSession) == 0) {
    std::cerr << "[" << ArchName() << "] server missing v1.1 input session cap\n";
    return 19;
  }

  uint32_t req_id = 10;
  auto send_and_recv = [&](MessageType send_type,
                           const std::vector<uint8_t>& payload,
                           Frame& out_reply) -> bool {
    const uint32_t id = req_id++;
    if (client.SendFrame(static_cast<uint16_t>(send_type), id, payload, 3000) !=
        TransportStatus::kOk) {
      return false;
    }
    if (client.RecvFrame(out_reply, 3000) != TransportStatus::kOk) {
      return false;
    }
    return out_reply.header.request_id == id;
  };

  // 1. CreateSession
  Frame reply;
  if (!send_and_recv(MessageType::kCreateSessionRequest, {}, reply) ||
      reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kCreateSessionResponse)) {
    std::cerr << "[" << ArchName() << "] CreateSession failed\n";
    return 20;
  }
  CreateSessionResponse created;
  if (DecodeCreateSessionResponse(reply.payload, created) != ErrorCode::kOk ||
      created.session_id == 0) {
    return 21;
  }
  const uint64_t sid = created.session_id;

  // 2. Verify cross-connection session isolation: another client cannot use sid.
  {
    PipeClient intruder;
    if (intruder.Connect(pipe_name, 3000) != TransportStatus::kOk) return 22;
    HelloResponse hr2;
    if (DoHello(intruder, ChannelKind::kInput, false, hr2) != 0) return 23;
    std::vector<uint8_t> p;
    EncodeProcessKeyRequest(ProcessKeyRequest{sid, 1, 1, 'a', 0}, p);
    if (intruder.SendFrame(static_cast<uint16_t>(MessageType::kProcessKeyRequest),
                           2, p, 2000) != TransportStatus::kOk) {
      return 24;
    }
    Frame err_frame;
    if (intruder.RecvFrame(err_frame, 2000) != TransportStatus::kOk ||
        err_frame.header.message_type !=
            static_cast<uint16_t>(MessageType::kErrorResponse)) {
      return 25;
    }
    ErrorResponse err;
    if (DecodeErrorResponse(err_frame.payload, err) != ErrorCode::kOk ||
        err.code != ErrorCode::kSessionNotFound) {
      std::cerr << "[" << ArchName() << "] cross-connection session isolation failed\n";
      return 26;
    }
  }

  // 3. ActivateSession + SetHostContext
  std::vector<uint8_t> payload;
  EncodeActivateSessionRequest(
      ActivateSessionRequest{sid, 1, false, "notepad.exe"}, payload);
  if (!send_and_recv(MessageType::kActivateSessionRequest, payload, reply) ||
      reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kSnapshotResponse)) {
    return 30;
  }

  EncodeSetHostContextRequest(
      SetHostContextRequest{sid, 1, 1, 3, false, "桌面输入验证上文"}, payload);
  if (!send_and_recv(MessageType::kSetHostContextRequest, payload, reply) ||
      reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kAckResponse)) {
    return 31;
  }

  // 4. Type "nihao" -> expect candidates starting with "你好", then select '1'.
  uint32_t key_seq = 1;
  SnapshotResponse snap;
  for (char ch : std::string("nihao")) {
    EncodeProcessKeyRequest(ProcessKeyRequest{sid, 1, key_seq++, ch, 0}, payload);
    if (!send_and_recv(MessageType::kProcessKeyRequest, payload, reply) ||
        reply.header.message_type !=
            static_cast<uint16_t>(MessageType::kSnapshotResponse) ||
        DecodeSnapshotResponse(reply.payload, snap) != ErrorCode::kOk) {
      return 40;
    }
  }
  if (!snap.handled || !snap.composing || snap.candidates.empty() ||
      snap.candidates[0].text != "你好") {
    std::cerr << "[" << ArchName() << "] unexpected nihao snapshot (cands="
              << snap.candidates.size() << ")\n";
    return 41;
  }

  EncodeProcessKeyRequest(ProcessKeyRequest{sid, 1, key_seq++, '1', 0}, payload);
  if (!send_and_recv(MessageType::kProcessKeyRequest, payload, reply) ||
      DecodeSnapshotResponse(reply.payload, snap) != ErrorCode::kOk ||
      snap.commit_text != "你好" || snap.composing) {
    std::cerr << "[" << ArchName() << "] commit failed: '" << snap.commit_text
              << "'\n";
    return 42;
  }
  // 没声明 kCapPageCommit 的客户端（旧 TIP）收不到新字段；上屏失败的回报服务照收
  if (snap.page_token != 0 || snap.commit_id != 0) return 43;
  EncodeCommitResultRequest(CommitResultRequest{sid, 1, false}, payload);
  if (!send_and_recv(MessageType::kCommitResultRequest, payload, reply) ||
      reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kAckResponse)) {
    return 44;
  }

  // 5. Secure input mode
  EncodeActivateSessionRequest(
      ActivateSessionRequest{sid, 2, true, "notepad.exe"}, payload);
  if (!send_and_recv(MessageType::kActivateSessionRequest, payload, reply)) {
    return 60;
  }
  EncodeSetHostContextRequest(
      SetHostContextRequest{sid, 2, 2, 3, true, "secret-password"}, payload);
  if (!send_and_recv(MessageType::kSetHostContextRequest, payload, reply)) {
    return 61;
  }
  // 宿主上文只在核心内部使用（单测见 input-core/tests/core_unit_tests.cpp 的 ctxlink_host）：
  // 这里只确认安全输入下照常出词
  for (char ch : std::string("nihao")) {
    EncodeProcessKeyRequest(ProcessKeyRequest{sid, 2, key_seq++, ch, 0}, payload);
    if (!send_and_recv(MessageType::kProcessKeyRequest, payload, reply) ||
        DecodeSnapshotResponse(reply.payload, snap) != ErrorCode::kOk) {
      return 62;
    }
  }
  if (snap.candidates.empty() || snap.candidates[0].text != "你好") {
    std::cerr << "[" << ArchName() << "] secure_input broke candidates: '"
              << (snap.candidates.empty() ? "<empty>" : snap.candidates[0].text)
              << "'\n";
    return 63;
  }
  EncodeCommandRequest(CommandRequest{sid, 2, key_seq++, 7 /*CLEAR*/, 0}, payload);
  if (!send_and_recv(MessageType::kCommandRequest, payload, reply)) return 64;

  // 6. Deactivate + DestroySession
  EncodeDeactivateSessionRequest(DeactivateSessionRequest{sid, 2}, payload);
  if (!send_and_recv(MessageType::kDeactivateSessionRequest, payload, reply)) {
    return 70;
  }
  EncodeDestroySessionRequest(DestroySessionRequest{sid}, payload);
  if (!send_and_recv(MessageType::kDestroySessionRequest, payload, reply)) {
    return 71;
  }

  std::cout << "[" << ArchName()
            << "] Desktop input E2E suite passed (real core + secure_input + isolation)\n";
  return 0;
}

// 新输入核心（ime-136）的页令牌与上屏回报：过期的页不执行；上屏失败的词不学习，成功的才学
int RunPageCommitSuite(const std::wstring& pipe_name) {
  PipeClient client;
  HelloResponse hello;
  if (client.Connect(pipe_name, 3000) != TransportStatus::kOk ||
      DoHello(client, ChannelKind::kInput, false, hello, kCapPageCommit) != 0 ||
      (hello.capabilities & kCapPageCommit) == 0) {
    return 1;
  }
  uint32_t req_id = 10;
  uint32_t key_seq = 1;
  uint64_t sid = 0;
  std::vector<uint8_t> payload;
  Frame reply;
  SnapshotResponse snap;
  auto exchange = [&](MessageType type, MessageType expect) {
    const uint32_t id = req_id++;
    return client.SendFrame(static_cast<uint16_t>(type), id, payload, 3000) == TransportStatus::kOk &&
           client.RecvFrame(reply, 3000) == TransportStatus::kOk && reply.header.request_id == id &&
           reply.header.message_type == static_cast<uint16_t>(expect);
  };
  auto snapshot = [&](MessageType type) {
    return exchange(type, MessageType::kSnapshotResponse) &&
           DecodeSnapshotResponse(reply.payload, snap) == ErrorCode::kOk;
  };
  auto type_keys = [&](const char* keys) {
    for (; *keys; ++keys) {
      EncodeProcessKeyRequest(ProcessKeyRequest{sid, 1, key_seq++, *keys, 0}, payload);
      if (!snapshot(MessageType::kProcessKeyRequest)) return false;
    }
    return !snap.candidates.empty();
  };
  auto command = [&](int32_t cmd, int32_t arg, uint64_t token) {
    CommandRequest req{sid, 1, key_seq++, cmd, arg};
    req.page_token = token;
    EncodeCommandRequest(req, payload);
    return snapshot(MessageType::kCommandRequest);
  };
  constexpr int32_t kSelect = 1, kClear = 7;  // SUZU_CMD_SELECT、SUZU_CMD_CLEAR_COMPOSITION

  payload.clear();
  CreateSessionResponse created;
  if (!exchange(MessageType::kCreateSessionRequest, MessageType::kCreateSessionResponse) ||
      DecodeCreateSessionResponse(reply.payload, created) != ErrorCode::kOk) {
    return 2;
  }
  sid = created.session_id;
  EncodeActivateSessionRequest(ActivateSessionRequest{sid, 1, false, "notepad.exe"}, payload);
  if (!snapshot(MessageType::kActivateSessionRequest)) return 3;

  if (!type_keys("niha")) return 10;
  const uint64_t stale = snap.page_token;
  if (!type_keys("o") || stale == 0 || snap.page_token == 0 || snap.page_token == stale) return 11;
  if (!command(kSelect, 0, stale) || snap.handled || !snap.commit_text.empty() || !snap.composing) return 12;

  const std::string first = snap.candidates[0].text;
  const std::string target = snap.candidates[1].text;
  if (!command(kSelect, 1, snap.page_token) || snap.commit_text != target || snap.commit_id == 0) return 13;
  EncodeCommitResultRequest(CommitResultRequest{sid, snap.commit_id, false}, payload);
  if (!exchange(MessageType::kCommitResultRequest, MessageType::kAckResponse)) return 14;
  if (!type_keys("nihao") || snap.candidates[0].text != first) return 15;

  // 不回报视为成功：同一个词最终学到第一位
  for (int i = 0; i < 5 && snap.candidates[0].text != target; ++i) {
    int32_t at = 0;
    while (at < static_cast<int32_t>(snap.candidates.size()) && snap.candidates[at].text != target) ++at;
    if (!command(kSelect, at, snap.page_token) || snap.commit_text != target) return 16;
    if (!type_keys("nihao")) return 17;
  }
  if (snap.candidates[0].text != target) return 18;
  if (!command(kClear, 0, 0) || snap.composing) return 19;
  EncodeDestroySessionRequest(DestroySessionRequest{sid}, payload);
  if (!exchange(MessageType::kDestroySessionRequest, MessageType::kDestroySessionResponse)) return 20;
  std::cout << "[" << ArchName() << "] page token + commit result suite passed\n";
  return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) {
    std::cerr << "Usage: win_ipc_client <input_pipe> [--print-instance | "
                 "--hold-idle <event> | --expect-recv-timeout | --desktop-input | --page-commit | <control_pipe>]\n";
    return 2;
  }
  const std::wstring input_pipe = argv[1];

  if (argc >= 3 && std::wstring(argv[2]) == L"--print-instance") {
    std::string instance_id;
    if (int rc = TestHandshakeAndPing(input_pipe, false, instance_id); rc != 0) {
      return rc;
    }
    std::cout << instance_id << "\n";
    return 0;
  }
  if (argc >= 4 && std::wstring(argv[2]) == L"--hold-idle") {
    return RunHoldIdleMode(input_pipe, argv[3]);
  }
  if (argc >= 3 && std::wstring(argv[2]) == L"--expect-recv-timeout") {
    return RunExpectRecvTimeoutMode(input_pipe);
  }
  if (argc >= 3 && std::wstring(argv[2]) == L"--desktop-input") {
    return RunDesktopInputSuite(input_pipe);
  }

  if (argc >= 3 && std::wstring(argv[2]) == L"--page-commit") {
    const int rc = RunPageCommitSuite(input_pipe);
    if (rc != 0) std::cerr << "[" << ArchName() << "] page-commit failed: " << rc << "\n";
    return rc;
  }

  const std::wstring control_pipe = (argc >= 3) ? argv[2] : L"";

  std::string instance_id;
  if (int rc = TestHandshakeAndPing(input_pipe, false, instance_id); rc != 0) {
    std::cerr << "[" << ArchName() << "] TestHandshakeAndPing failed: " << rc << "\n";
    return rc;
  }
  std::string instance_id_split;
  if (int rc = TestHandshakeAndPing(input_pipe, true, instance_id_split);
      rc != 0 || instance_id_split != instance_id) {
    std::cerr << "[" << ArchName() << "] Split frame test failed: " << rc << "\n";
    return 20 + rc;
  }
  if (int rc = TestWrongChannelRejected(input_pipe, ChannelKind::kControl); rc != 0) {
    std::cerr << "[" << ArchName() << "] Input pipe accepted Control channel: " << rc << "\n";
    return 30 + rc;
  }
  if (!control_pipe.empty()) {
    if (int rc = TestControlEndpointRejectsForeignExe(control_pipe); rc != 0) {
      std::cerr << "[" << ArchName()
                << "] Control pipe accepted foreign exe win_ipc_client: " << rc
                << "\n";
      return 35 + rc;
    }
  }
  if (int rc = TestVersionMismatch(input_pipe); rc != 0) {
    std::cerr << "[" << ArchName() << "] TestVersionMismatch failed: " << rc << "\n";
    return 40 + rc;
  }
  if (int rc = TestRejectBeforeHello(input_pipe); rc != 0) {
    std::cerr << "[" << ArchName() << "] TestRejectBeforeHello failed: " << rc << "\n";
    return 60 + rc;
  }
  if (int rc = TestTruncatedFrameDisconnect(input_pipe); rc != 0) {
    std::cerr << "[" << ArchName() << "] TestTruncatedFrameDisconnect failed: " << rc << "\n";
    return 80 + rc;
  }
  if (int rc = TestConnectMissingPipe(); rc != 0) {
    std::cerr << "[" << ArchName() << "] TestConnectMissingPipe failed: " << rc << "\n";
    return 100 + rc;
  }

  std::cout << "[" << ArchName() << "] IPC integration suite passed (instance="
            << instance_id << ")\n";
  return 0;
}
