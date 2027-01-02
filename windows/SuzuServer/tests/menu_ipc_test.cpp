#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/frame.h>
#include <suzu/win/protocol/messages.h>
#include <suzu/win/transport/pipe_client.h>

namespace {

using namespace suzu::win::protocol;
using namespace suzu::win::transport;

int g_failures = 0;

void Check(bool ok, const char* what, int line) {
  if (!ok) {
    std::fprintf(stderr, "FAIL line %d: %s\n", line, what);
    ++g_failures;
  }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

struct ServerProc {
  PROCESS_INFORMATION pi{};
  HANDLE ready_ev = nullptr;
  HANDLE stop_ev = nullptr;

  bool Start(const std::wstring& exe,
             const std::wstring& pipe_name,
             const std::wstring& mutex_name,
             const std::wstring& data_dir,
             const std::wstring& ready_name,
             const std::wstring& stop_name) {
    ready_ev = CreateEventW(nullptr, TRUE, FALSE, ready_name.c_str());
    stop_ev = CreateEventW(nullptr, TRUE, FALSE, stop_name.c_str());
    if (!ready_ev || !stop_ev) return false;

    std::wstring cmd = L"\"" + exe + L"\" --pipe-name \"" + pipe_name +
                       L"\" --control-pipe-name \"" + pipe_name + L".Control" +
                       L"\" --mutex-name \"" + mutex_name +
                       L"\" --data-dir \"" + data_dir +
                       L"\" --ready-event \"" + ready_name +
                       L"\" --stop-event \"" + stop_name +
                       L"\" --no-tray";
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    if (!CreateProcessW(exe.c_str(), buf.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
      return false;
    }
    return WaitForSingleObject(ready_ev, 10000) == WAIT_OBJECT_0;
  }

  DWORD StopAndWait() {
    DWORD code = static_cast<DWORD>(-1);
    if (stop_ev) SetEvent(stop_ev);
    if (pi.hProcess) {
      WaitForSingleObject(pi.hProcess, 10000);
      GetExitCodeProcess(pi.hProcess, &code);
      CloseHandle(pi.hProcess);
      pi.hProcess = nullptr;
    }
    if (pi.hThread) {
      CloseHandle(pi.hThread);
      pi.hThread = nullptr;
    }
    if (ready_ev) {
      CloseHandle(ready_ev);
      ready_ev = nullptr;
    }
    if (stop_ev) {
      CloseHandle(stop_ev);
      stop_ev = nullptr;
    }
    return code;
  }

  ~ServerProc() { StopAndWait(); }
};

bool SendAndRecv(PipeClient& pipe,
                 uint16_t type,
                 uint32_t req_id,
                 const std::vector<uint8_t>& payload,
                 Frame& out_reply) {
  return pipe.SendFrame(type, req_id, payload, 2000) == TransportStatus::kOk &&
         pipe.RecvFrame(out_reply, 2000) == TransportStatus::kOk &&
         out_reply.header.request_id == req_id;
}

bool ExpectError(PipeClient& pipe,
                 uint16_t type,
                 uint32_t req_id,
                 const std::vector<uint8_t>& payload,
                 ErrorCode expected,
                 bool allow_alt = false,
                 ErrorCode alt = ErrorCode::kOk) {
  Frame reply;
  if (!SendAndRecv(pipe, type, req_id, payload, reply)) return false;
  if (reply.header.message_type !=
      static_cast<uint16_t>(MessageType::kErrorResponse)) {
    return false;
  }
  ErrorResponse err;
  if (DecodeErrorResponse(reply.payload, err) != ErrorCode::kOk) return false;
  return err.code == expected || (allow_alt && err.code == alt);
}

void TestNormalIsolation(const std::wstring& exe,
                         const std::filesystem::path& dir) {
  const std::wstring id = std::to_wstring(GetCurrentProcessId()) + L".n";
  const std::wstring pipe_name = L"\\\\.\\pipe\\Suzu.MenuIpcTest." + id;
  const std::wstring mutex_name = L"Local\\Suzu.MenuIpcTest." + id;
  const std::wstring ready_name = L"Local\\Suzu.MenuIpcTest.Ready." + id;
  const std::wstring stop_name = L"Local\\Suzu.MenuIpcTest.Stop." + id;

  ServerProc srv;
  CHECK(srv.Start(exe, pipe_name, mutex_name, dir.wstring(), ready_name,
                  stop_name));

  // Input pipe checks.
  {
    PipeClient input;
    CHECK(input.Connect(pipe_name, 2000) == TransportStatus::kOk);
    HelloRequest hello;
    hello.channel = ChannelKind::kInput;
    hello.client_arch = ClientArch::kX64;
    hello.protocol_major = kProtocolMajorV1;
    hello.min_minor = kProtocolMinorV1;
    hello.max_minor = kProtocolMinorV1;
    hello.capabilities = kCapPing | kCapInputSession | kCapInputMenuState;
    hello.client_name = "menu_ipc_test";
    std::vector<uint8_t> payload;
    Frame reply;
    CHECK(EncodeHelloRequest(hello, payload) == ErrorCode::kOk);
    CHECK(SendAndRecv(input, static_cast<uint16_t>(MessageType::kHelloRequest),
                      1, payload, reply));
    HelloResponse hresp;
    CHECK(DecodeHelloResponse(reply.payload, hresp) == ErrorCode::kOk);
    CHECK((hresp.capabilities & kCapInputMenuState) != 0);

    // Unknown message type must fail cleanly.
    CHECK(ExpectError(input, 0x01FF, 2, {}, ErrorCode::kUnknownMessageType));

    // Unowned/forged session IDs must be rejected.
    CHECK(EncodeGetInputMenuStateRequest(GetInputMenuStateRequest{999},
                                         payload) == ErrorCode::kOk);
    CHECK(ExpectError(
        input, static_cast<uint16_t>(MessageType::kGetInputMenuStateRequest), 3,
        payload, ErrorCode::kSessionNotFound));

    CHECK(EncodeExecuteInputMenuCommandRequest(
              ExecuteInputMenuCommandRequest{999,
                                             InputMenuCommand::kSetAsciiModeOn},
              payload) == ErrorCode::kOk);
    CHECK(ExpectError(
        input,
        static_cast<uint16_t>(MessageType::kExecuteInputMenuCommandRequest), 4,
        payload, ErrorCode::kSessionNotFound));

    CHECK(EncodeExecuteInputMenuCommandRequest(
              ExecuteInputMenuCommandRequest{999,
                                             InputMenuCommand::kOpenSettings},
              payload) == ErrorCode::kOk);
    CHECK(ExpectError(
        input,
        static_cast<uint16_t>(MessageType::kExecuteInputMenuCommandRequest), 5,
        payload, ErrorCode::kSessionNotFound, true, ErrorCode::kUnauthorized));
  }

  // .Menu pipe rejects wrong channel kind.
  {
    PipeClient bad_menu;
    CHECK(bad_menu.Connect(pipe_name + L".Menu", 2000) == TransportStatus::kOk);
    HelloRequest hello;
    hello.channel = ChannelKind::kInput;
    hello.client_arch = ClientArch::kX64;
    hello.protocol_major = kProtocolMajorV1;
    hello.min_minor = kProtocolMinorV1;
    hello.max_minor = kProtocolMinorV1;
    hello.capabilities = kCapPing | kCapDesktopMenu;
    hello.client_name = "menu_ipc_test";
    std::vector<uint8_t> payload;
    CHECK(EncodeHelloRequest(hello, payload) == ErrorCode::kOk);
    CHECK(ExpectError(bad_menu,
                      static_cast<uint16_t>(MessageType::kHelloRequest), 1,
                      payload, ErrorCode::kUnauthorized));
  }

  // .Menu pipe enforces command whitelist & --stop-event launch restriction.
  {
    PipeClient menu;
    CHECK(menu.Connect(pipe_name + L".Menu", 2000) == TransportStatus::kOk);
    HelloRequest hello;
    hello.channel = ChannelKind::kMenu;
    hello.client_arch = ClientArch::kX64;
    hello.protocol_major = kProtocolMajorV1;
    hello.min_minor = kProtocolMinorV1;
    hello.max_minor = kProtocolMinorV1;
    hello.capabilities = kCapPing | kCapDesktopMenu;
    hello.client_name = "menu_ipc_test";
    std::vector<uint8_t> payload;
    Frame reply;
    CHECK(EncodeHelloRequest(hello, payload) == ErrorCode::kOk);
    CHECK(SendAndRecv(menu, static_cast<uint16_t>(MessageType::kHelloRequest),
                      1, payload, reply));
    HelloResponse hresp;
    CHECK(DecodeHelloResponse(reply.payload, hresp) == ErrorCode::kOk);
    CHECK((hresp.capabilities & kCapDesktopMenu) != 0);

    // Control request forbidden on .Menu.
    CHECK(EncodeControlRequest(ControlRequest{"settings.read", "{}"},
                               payload) == ErrorCode::kOk);
    CHECK(ExpectError(menu, static_cast<uint16_t>(MessageType::kControlRequest),
                      2, payload, ErrorCode::kUnauthorized));

    // CreateSession forbidden on .Menu.
    CHECK(ExpectError(menu,
                      static_cast<uint16_t>(MessageType::kCreateSessionRequest),
                      3, {}, ErrorCode::kUnauthorized));

    // Input option command forbidden on .Menu.
    CHECK(EncodeExecuteInputMenuCommandRequest(
              ExecuteInputMenuCommandRequest{0,
                                             InputMenuCommand::kSetAsciiModeOn},
              payload) == ErrorCode::kOk);
    CHECK(ExpectError(
        menu,
        static_cast<uint16_t>(MessageType::kExecuteInputMenuCommandRequest), 4,
        payload, ErrorCode::kUnauthorized));

    // External launches rejected under --stop-event.
    for (const auto cmd :
         {InputMenuCommand::kOpenSettings, InputMenuCommand::kOpenUserDir}) {
      CHECK(EncodeExecuteInputMenuCommandRequest(
                ExecuteInputMenuCommandRequest{0, cmd}, payload) ==
            ErrorCode::kOk);
      CHECK(SendAndRecv(
          menu,
          static_cast<uint16_t>(MessageType::kExecuteInputMenuCommandRequest),
          5, payload, reply));
      CHECK(reply.header.message_type ==
            static_cast<uint16_t>(
                MessageType::kExecuteInputMenuCommandResponse));
      ExecuteInputMenuCommandResponse mresp;
      CHECK(DecodeExecuteInputMenuCommandResponse(reply.payload, mresp) ==
            ErrorCode::kOk);
      CHECK(mresp.status == InputMenuExecStatus::kRejected);
    }

    // AI toggle completes cleanly (kQueued or kRejected) without stalling.
    CHECK(EncodeExecuteInputMenuCommandRequest(
              ExecuteInputMenuCommandRequest{0,
                                             InputMenuCommand::kSetAiEnabledOff},
              payload) == ErrorCode::kOk);
    CHECK(SendAndRecv(
        menu,
        static_cast<uint16_t>(MessageType::kExecuteInputMenuCommandRequest), 6,
        payload, reply));
    CHECK(reply.header.message_type ==
          static_cast<uint16_t>(MessageType::kExecuteInputMenuCommandResponse));
    ExecuteInputMenuCommandResponse mresp;
    CHECK(DecodeExecuteInputMenuCommandResponse(reply.payload, mresp) ==
          ErrorCode::kOk);
    CHECK(mresp.status == InputMenuExecStatus::kQueued ||
          mresp.status == InputMenuExecStatus::kRejected);
  }

  // Non-SuzuSettings desktop process must be rejected on .Control pipe.
  {
    PipeClient control;
    const TransportStatus cst =
        control.Connect(pipe_name + L".Control", 1000, 0);
    if (cst == TransportStatus::kOk) {
      HelloRequest hello;
      hello.channel = ChannelKind::kControl;
      hello.client_arch = ClientArch::kX64;
      hello.protocol_major = kProtocolMajorV1;
      hello.min_minor = kProtocolMinorV1;
      hello.max_minor = kProtocolMinorV1;
      hello.capabilities = kCapPing | kCapControlStatus;
      hello.client_name = "menu_ipc_test_untrusted";
      std::vector<uint8_t> payload;
      Frame reply;
      CHECK(EncodeHelloRequest(hello, payload) == ErrorCode::kOk);
      CHECK(!SendAndRecv(control,
                         static_cast<uint16_t>(MessageType::kHelloRequest), 1,
                         payload, reply));
    } else {
      CHECK(cst == TransportStatus::kAccessDenied ||
            cst == TransportStatus::kDisconnected);
    }
  }

  CHECK(srv.StopAndWait() == 0);
}

void TestMenuPipeFailureDegrades(const std::wstring& exe,
                                 const std::filesystem::path& dir) {
  const std::wstring id = std::to_wstring(GetCurrentProcessId()) + L".d";
  const std::wstring pipe_name = L"\\\\.\\pipe\\Suzu.MenuIpcTest." + id;
  const std::wstring mutex_name = L"Local\\Suzu.MenuIpcTest." + id;
  const std::wstring ready_name = L"Local\\Suzu.MenuIpcTest.Ready." + id;
  const std::wstring stop_name = L"Local\\Suzu.MenuIpcTest.Stop." + id;

  // Pre-occupy <pipe>.Menu so menu_server fails to create its first instance.
  HANDLE blocker = CreateNamedPipeW(
      (pipe_name + L".Menu").c_str(),
      PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
      PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, nullptr);
  CHECK(blocker != INVALID_HANDLE_VALUE);

  ServerProc srv;
  CHECK(srv.Start(exe, pipe_name, mutex_name, dir.wstring(), ready_name,
                  stop_name));

  // Input pipe must still accept Hello + Ping cleanly.
  {
    PipeClient input;
    CHECK(input.Connect(pipe_name, 2000) == TransportStatus::kOk);
    HelloRequest hello;
    hello.channel = ChannelKind::kInput;
    hello.client_arch = ClientArch::kX64;
    hello.protocol_major = kProtocolMajorV1;
    hello.min_minor = kProtocolMinorV1;
    hello.max_minor = kProtocolMinorV1;
    hello.capabilities = kCapPing | kCapInputSession | kCapInputMenuState;
    hello.client_name = "menu_ipc_degrade";
    std::vector<uint8_t> payload;
    Frame reply;
    CHECK(EncodeHelloRequest(hello, payload) == ErrorCode::kOk);
    CHECK(SendAndRecv(input, static_cast<uint16_t>(MessageType::kHelloRequest),
                      1, payload, reply));
    CHECK(reply.header.message_type ==
          static_cast<uint16_t>(MessageType::kHelloResponse));

    CHECK(EncodePingRequest(PingRequest{12345, "ok"}, payload) ==
          ErrorCode::kOk);
    CHECK(SendAndRecv(input, static_cast<uint16_t>(MessageType::kPingRequest),
                      2, payload, reply));
    CHECK(reply.header.message_type ==
          static_cast<uint16_t>(MessageType::kPingResponse));
    PingResponse presp;
    CHECK(DecodePingResponse(reply.payload, presp) == ErrorCode::kOk &&
          presp.nonce == 12345 && presp.echo_tag == "ok");
  }

  CHECK(srv.StopAndWait() == 0);
  if (blocker != INVALID_HANDLE_VALUE) CloseHandle(blocker);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: menu_ipc_test <SuzuServer.exe> <scratch_dir>\n");
    return 2;
  }
  const std::wstring exe = argv[1];
  const std::filesystem::path scratch = argv[2];
  std::error_code ec;
  std::filesystem::remove_all(scratch, ec);
  std::filesystem::create_directories(scratch, ec);

  TestNormalIsolation(exe, scratch / L"normal");
  TestMenuPipeFailureDegrades(exe, scratch / L"degrade");

  std::filesystem::remove_all(scratch, ec);
  if (g_failures > 0) {
    std::fprintf(stderr, "%d menu IPC test failure(s)\n", g_failures);
    return 1;
  }
  std::printf("All suzu_win_server_menu_ipc_test checks passed.\n");
  return 0;
}
