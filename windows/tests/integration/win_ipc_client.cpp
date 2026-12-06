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
            HelloResponse& out_resp) {
  HelloRequest hello;
  hello.channel = channel;
  hello.client_arch = CurrentArch();
  hello.protocol_major = kProtocolMajorV1;
  hello.min_minor = kProtocolMinorV0;
  hello.max_minor = kProtocolMinorV0;
  hello.capabilities = kCapPing;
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

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) {
    std::cerr << "Usage: win_ipc_client <input_pipe> [--print-instance | "
                 "--hold-idle <event> | --expect-recv-timeout | <control_pipe>]\n";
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
    if (int rc = TestWrongChannelRejected(control_pipe, ChannelKind::kInput); rc != 0) {
      std::cerr << "[" << ArchName() << "] Control pipe accepted Input channel: " << rc << "\n";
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
