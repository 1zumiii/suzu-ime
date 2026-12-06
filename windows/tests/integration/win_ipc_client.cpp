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

int TestHandshakeAndPing(const std::wstring& pipe_name,
                         bool split_writes,
                         std::string& out_instance_id) {
  PipeClient client;
  if (client.Connect(pipe_name, 3000) != TransportStatus::kOk) {
    std::cerr << "[" << ArchName() << "] connect failed\n";
    return 1;
  }

  HelloRequest hello;
  hello.channel = ChannelKind::kInput;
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
    // Split header and payload across multiple writes to test partial framing.
    const size_t split1 = 7;
    const size_t split2 = 16;
    if (client.SendRaw(wire.data(), split1, 2000) != TransportStatus::kOk ||
        client.SendRaw(wire.data() + split1, split2 - split1, 2000) !=
            TransportStatus::kOk ||
        client.SendRaw(wire.data() + split2, wire.size() - split2, 2000) !=
            TransportStatus::kOk) {
      std::cerr << "[" << ArchName() << "] split send failed\n";
      return 3;
    }
  } else {
    if (client.SendFrame(static_cast<uint16_t>(MessageType::kHelloRequest), 1,
                         payload, 2000) != TransportStatus::kOk) {
      std::cerr << "[" << ArchName() << "] hello send failed\n";
      return 3;
    }
  }

  Frame reply;
  if (client.RecvFrame(reply, 2000) != TransportStatus::kOk) {
    std::cerr << "[" << ArchName() << "] hello recv failed\n";
    return 4;
  }
  if (reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kHelloResponse) ||
      reply.header.request_id != 1) {
    std::cerr << "[" << ArchName() << "] unexpected hello reply\n";
    return 5;
  }

  HelloResponse hello_resp;
  if (DecodeHelloResponse(reply.payload, hello_resp) != ErrorCode::kOk) {
    return 6;
  }
  out_instance_id = hello_resp.server_instance_id;

  PingRequest ping{0xCAFEBABE12345678ull, std::string("ping-") + ArchName()};
  if (EncodePingRequest(ping, payload) != ErrorCode::kOk) return 7;
  if (client.SendFrame(static_cast<uint16_t>(MessageType::kPingRequest), 2,
                       payload, 2000) != TransportStatus::kOk) {
    std::cerr << "[" << ArchName() << "] ping send failed\n";
    return 8;
  }
  if (client.RecvFrame(reply, 2000) != TransportStatus::kOk) {
    std::cerr << "[" << ArchName() << "] ping recv failed\n";
    return 9;
  }
  if (reply.header.message_type !=
          static_cast<uint16_t>(MessageType::kPingResponse) ||
      reply.header.request_id != 2) {
    std::cerr << "[" << ArchName() << "] unexpected ping reply\n";
    return 10;
  }
  PingResponse ping_resp;
  if (DecodePingResponse(reply.payload, ping_resp) != ErrorCode::kOk) {
    return 11;
  }
  if (ping_resp.nonce != ping.nonce || ping_resp.echo_tag != ping.echo_tag ||
      ping_resp.server_instance_id != out_instance_id) {
    std::cerr << "[" << ArchName() << "] ping echo mismatch\n";
    return 12;
  }
  return 0;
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
  if (err.code != ErrorCode::kVersionMismatch) {
    std::cerr << "[" << ArchName() << "] expected kVersionMismatch, got "
              << static_cast<int>(err.code) << "\n";
    return 7;
  }
  return 0;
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
  if (err.code != ErrorCode::kUnauthorized) return 7;
  return 0;
}

int TestTruncatedFrameDisconnect(const std::wstring& pipe_name) {
  PipeClient client;
  if (client.Connect(pipe_name, 3000) != TransportStatus::kOk) return 1;

  // Send only 6 bytes of a 16-byte header, then close immediately.
  // Server must tolerate the truncated frame without crashing or leaking.
  const uint8_t partial[6] = {'S', 'Z', 'P', '1', 0x01, 0x00};
  if (client.SendRaw(partial, sizeof(partial), 1000) != TransportStatus::kOk) {
    return 2;
  }
  client.Close();
  return 0;
}

int TestTimeoutOnMissingPipe() {
  PipeClient client;
  const TransportStatus st =
      client.Connect(L"\\\\.\\pipe\\Suzu.NonExistent.TestPipe.999999", 150);
  if (st != TransportStatus::kConnectFailed && st != TransportStatus::kTimeout) {
    std::cerr << "[" << ArchName() << "] unexpected missing-pipe status\n";
    return 1;
  }
  return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) {
    std::cerr << "Usage: win_ipc_client <pipe_name> [--print-instance]\n";
    return 2;
  }
  const std::wstring pipe_name = argv[1];
  const bool print_instance_only =
      (argc >= 3 && std::wstring(argv[2]) == L"--print-instance");

  std::string instance_id;
  if (int rc = TestHandshakeAndPing(pipe_name, false, instance_id); rc != 0) {
    std::cerr << "[" << ArchName() << "] TestHandshakeAndPing failed: " << rc
              << "\n";
    return rc;
  }
  if (print_instance_only) {
    std::cout << instance_id << "\n";
    return 0;
  }

  std::string instance_id_split;
  if (int rc = TestHandshakeAndPing(pipe_name, true, instance_id_split);
      rc != 0 || instance_id_split != instance_id) {
    std::cerr << "[" << ArchName() << "] Split frame test failed: " << rc
              << "\n";
    return 20 + rc;
  }
  if (int rc = TestVersionMismatch(pipe_name); rc != 0) {
    std::cerr << "[" << ArchName() << "] TestVersionMismatch failed: " << rc
              << "\n";
    return 40 + rc;
  }
  if (int rc = TestRejectBeforeHello(pipe_name); rc != 0) {
    std::cerr << "[" << ArchName() << "] TestRejectBeforeHello failed: " << rc
              << "\n";
    return 60 + rc;
  }
  if (int rc = TestTruncatedFrameDisconnect(pipe_name); rc != 0) {
    std::cerr << "[" << ArchName()
              << "] TestTruncatedFrameDisconnect failed: " << rc << "\n";
    return 80 + rc;
  }
  if (int rc = TestTimeoutOnMissingPipe(); rc != 0) {
    std::cerr << "[" << ArchName()
              << "] TestTimeoutOnMissingPipe failed: " << rc << "\n";
    return 100 + rc;
  }

  std::cout << "[" << ArchName() << "] IPC integration suite passed (instance="
            << instance_id << ")\n";
  return 0;
}
