// 首键测试：服务从零启动（没有词库索引）的同时，像真实打字一样每隔一会儿按一个键，
// 看每个键的去向：进了输入法、按普通字母交给应用，或者先声明吞掉又退回（微信、WPS 等会因此丢键）。
//
//   first_key_test <输入管道> <按键总时长 ms> [最晚恢复 ms]
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "ipc_session_client.h"

int wmain(int argc, wchar_t** argv) {
  if (argc < 3) return 87;
  using namespace suzu::win;
  tip::IpcSessionClient client(argv[1]);
  const ULONGLONG total = _wtoi(argv[2]);
  const ULONGLONG limit = argc > 3 ? _wtoi(argv[3]) : 0;
  const ULONGLONG t0 = GetTickCount64();
  LARGE_INTEGER freq, a, b;
  QueryPerformanceFrequency(&freq);

  protocol::SnapshotResponse snap;
  client.Activate("first_key_test.exe", false, snap);
  int raw = 0, claimed_lost = 0, handled = 0;
  double first_ms = 0, slowest = 0;
  ULONGLONG first_at = 0, pipe_at = 0;
  while (GetTickCount64() - t0 < total) {
    if (pipe_at == 0 && WaitNamedPipeW(argv[1], 1)) pipe_at = GetTickCount64() - t0;
    QueryPerformanceCounter(&a);
    client.RestoreIfLost();                     // OnTestKeyDown
    const bool claim = client.IsConnected();
    const bool ok = claim && client.ProcessKey('a', 0, snap) && snap.handled;
    QueryPerformanceCounter(&b);
    const double ms = (b.QuadPart - a.QuadPart) * 1000.0 / freq.QuadPart;
    if (ms > slowest) slowest = ms;
    if (ok) {
      if (handled++ == 0) {
        first_ms = ms;
        first_at = GetTickCount64() - t0;
      }
      client.SendCommand(7, 0, snap);           // 清掉组字（kCmdClearComposition）
    } else if (claim) {
      ++claimed_lost;
    } else {
      ++raw;
    }
    Sleep(120);
  }
  std::printf("pipe_open=%llums first_handled=%llums first_key=%.1fms slowest=%.1fms handled=%d raw=%d claimed_then_failed=%d\n",
              pipe_at, first_at, first_ms, slowest, handled, raw, claimed_lost);
  if (handled == 0) return 1;
  return limit != 0 && first_at > pipe_at + limit ? 2 : 0;
}
