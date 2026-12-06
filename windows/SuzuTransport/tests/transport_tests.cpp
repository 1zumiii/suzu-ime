#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <iostream>
#include <string>

#include <suzu/win/transport/pipe_endpoint.h>
#include <suzu/win/transport/pipe_server.h>

namespace {

using namespace suzu::win::transport;

int g_failures = 0;

void Expect(bool cond, const char* expr, int line) {
  if (!cond) {
    std::cerr << "FAIL line " << line << ": " << expr << "\n";
    ++g_failures;
  }
}

#define EXPECT(expr) Expect((expr), #expr, __LINE__)

void TestDefaultSidAndSessionNames() {
  std::wstring sid;
  EXPECT(GetCurrentUserSid(sid));
  EXPECT(!sid.empty());
  const std::wstring session_str = std::to_wstring(GetCurrentSessionId());

  const std::wstring input_pipe = BuildDefaultInputPipeName();
  const std::wstring control_pipe = BuildDefaultControlPipeName();
  const std::wstring mutex_name = BuildDefaultServerMutexName();

  EXPECT(!input_pipe.empty());
  EXPECT(!control_pipe.empty());
  EXPECT(!mutex_name.empty());
  EXPECT(input_pipe != control_pipe);
  EXPECT(input_pipe.find(sid) != std::wstring::npos);
  EXPECT(input_pipe.find(session_str) != std::wstring::npos);
  EXPECT(control_pipe.find(sid) != std::wstring::npos);
  EXPECT(control_pipe.find(session_str) != std::wstring::npos);
  EXPECT(mutex_name.find(sid) != std::wstring::npos);
  EXPECT(mutex_name.find(session_str) != std::wstring::npos);
}

void TestFirstPipeInstanceRejectsSquatting() {
  const std::wstring squat_pipe =
      L"\\\\.\\pipe\\Suzu.SquatTest." + std::to_wstring(GetCurrentProcessId());

  HANDLE squatter = CreateNamedPipeW(
      squat_pipe.c_str(),
      PIPE_ACCESS_DUPLEX,
      PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
      PIPE_UNLIMITED_INSTANCES,
      4096,
      4096,
      0,
      nullptr);
  EXPECT(squatter != INVALID_HANDLE_VALUE);

  PipeServer server;
  bool ready_called = false;
  const TransportStatus st = server.Run(
      squat_pipe,
      [](PipeConnection&) {},
      [&ready_called]() { ready_called = true; });

  EXPECT(st == TransportStatus::kAccessDenied);
  EXPECT(!ready_called);

  if (squatter != INVALID_HANDLE_VALUE) {
    CloseHandle(squatter);
  }
}

}  // namespace

int main() {
  TestDefaultSidAndSessionNames();
  TestFirstPipeInstanceRejectsSquatting();

  if (g_failures > 0) {
    std::cerr << g_failures << " transport test assertion(s) failed.\n";
    return 1;
  }
  std::cout << "All suzu_win_transport tests passed.\n";
  return 0;
}
