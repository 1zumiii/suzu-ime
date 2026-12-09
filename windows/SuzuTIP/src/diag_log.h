#pragma once

// 开发用的 TIP 诊断日志，只在编译时打开 SUZU_TIP_DIAG 才有内容（CMake 选项
// SUZU_TIP_DIAG，默认关闭）。发布包不开，宏展开为空，不产生任何代码和文件。
// 日志写到 %LOCALAPPDATA%\Suzu\logs\tip_diag.log，超过 1 MB 就重头写。
// 不记录按下的是什么键，也不记录输入内容，只记耗时、结果和重复次数。

#ifdef SUZU_TIP_DIAG

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <string>

namespace suzu::win::tip::diag {

inline void Write(const char* fmt, ...) noexcept {
  wchar_t base[MAX_PATH];
  const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return;
  std::wstring dir = std::wstring(base, n) + L"\\Suzu\\logs";
  CreateDirectoryW((std::wstring(base, n) + L"\\Suzu").c_str(), nullptr);
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring path = dir + L"\\tip_diag.log";

  wchar_t exe[MAX_PATH]{};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  const wchar_t* slash = wcsrchr(exe, L'\\');
  SYSTEMTIME t;
  GetLocalTime(&t);
  char head[160];
  std::snprintf(head, sizeof(head), "%02d:%02d:%02d.%03d pid=%lu %ls ", t.wHour, t.wMinute, t.wSecond,
                t.wMilliseconds, GetCurrentProcessId(), slash ? slash + 1 : exe);
  char body[256];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(body, sizeof(body), fmt, ap);
  va_end(ap);
  char line[460];
  const int len = std::snprintf(line, sizeof(line), "%s%s\r\n", head, body);
  if (len <= 0) return;

  HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  LARGE_INTEGER size{};
  if (GetFileSizeEx(h, &size) && size.QuadPart > 1024 * 1024) {
    SetFilePointer(h, 0, nullptr, FILE_BEGIN);
    SetEndOfFile(h);
  }
  DWORD written = 0;
  WriteFile(h, line, static_cast<DWORD>(len), &written, nullptr);
  CloseHandle(h);
}

inline ULONGLONG NowUs() noexcept {
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  return static_cast<ULONGLONG>(c.QuadPart) * 1000000ULL / static_cast<ULONGLONG>(f.QuadPart);
}

// 同一个键连续快速按下的次数（键盘连发、接收器抖动、UI 线程被卡住后堆积都会表现为这样）。
class RepeatWatch {
 public:
  // 返回连续次数；到 8 次时返回非零由调用方记一条日志，之后每 32 次再记一条。
  unsigned OnKeyDown(unsigned vk) noexcept {
    const ULONGLONG now = NowUs();
    if (vk == vk_ && now - last_us_ < 120000) {
      ++count_;
    } else {
      count_ = 1;
    }
    vk_ = vk;
    last_us_ = now;
    return (count_ == 8 || (count_ > 8 && count_ % 32 == 0)) ? count_ : 0;
  }

 private:
  unsigned vk_ = 0;
  ULONGLONG last_us_ = 0;
  unsigned count_ = 0;
};

}  // namespace suzu::win::tip::diag

#define SUZU_DIAG(...) ::suzu::win::tip::diag::Write(__VA_ARGS__)
#else
#define SUZU_DIAG(...) ((void)0)
#endif
