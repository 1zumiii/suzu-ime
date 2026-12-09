#include "cursor_swap.h"

#include <cstdlib>
#include <cstring>
#include <new>

#include "ipc_session_client.h"

namespace suzu::win::tip {

namespace {

constexpr ULONGLONG kEnabledCacheMs = 1000;
constexpr uint32_t kSwapRequestTimeoutMs = 2000;

std::wstring SettingsFilePath() {
  wchar_t buf[MAX_PATH];
  const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return {};
  return std::wstring(buf, n) + L"\\Suzu\\rime\\suzu_settings.yaml";
}

std::string ReadSmallFile(const std::wstring& path) {
  std::string out;
  if (path.empty()) return out;
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return out;
  LARGE_INTEGER size{};
  if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart <= 256 * 1024) {
    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    if (!ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &got, nullptr)) got = 0;
    out.resize(got);
  }
  CloseHandle(h);
  return out;
}

// 文件里一行形如   "suzu_fix/cursor_swap": true   。没有这一行就是默认值（开）。
bool ParseEnabled(const std::string& text) {
  static const char kKey[] = "\"suzu_fix/cursor_swap\"";
  const size_t at = text.find(kKey);
  if (at == std::string::npos) return true;
  size_t i = at + sizeof(kKey) - 1;
  while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == ':')) ++i;
  if (text.compare(i, 5, "false") == 0 || (i < text.size() && text[i] == '0')) return false;
  return true;
}

struct ThreadArgs {
  std::shared_ptr<SwapJob> job;
  HMODULE pinned = nullptr;
};

DWORD WINAPI SwapThread(LPVOID param) {
  auto* args = static_cast<ThreadArgs*>(param);
  std::shared_ptr<SwapJob> job = std::move(args->job);
  HMODULE pinned = args->pinned;
  delete args;

  bool ok = false;
  std::string lines;
  if (!job->abandoned.load()) {
    try {
      IpcSessionClient client;
      ok = client.CursorSwapOnce(job->text, job->cursor, lines, kSwapRequestTimeoutMs);
    } catch (...) {
      ok = false;
      lines.clear();
    }
  }
  job->ok = ok;
  job->lines = std::move(lines);
  job->done.store(true);
  job.reset();
  // 本线程的代码在 DLL 里：先释放 DLL 引用再退出，要用 FreeLibraryAndExitThread。
  FreeLibraryAndExitThread(pinned, 0);
  return 0;
}

}  // namespace

bool IsCursorSwapEnabled() noexcept {
  static bool cached = true;
  static ULONGLONG checked_at = 0;
  const ULONGLONG now = GetTickCount64();
  if (checked_at != 0 && now - checked_at < kEnabledCacheMs) return cached;
  checked_at = now;
  try {
    cached = ParseEnabled(ReadSmallFile(SettingsFilePath()));
  } catch (...) {
    cached = true;
  }
  return cached;
}

bool StartSwapJob(const std::shared_ptr<SwapJob>& job) {
  if (!job) return false;
  HMODULE pinned = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                          reinterpret_cast<LPCWSTR>(&SwapThread), &pinned) ||
      pinned == nullptr) {
    return false;
  }
  auto* args = new (std::nothrow) ThreadArgs{job, pinned};
  if (args == nullptr) {
    FreeLibrary(pinned);
    return false;
  }
  HANDLE th = CreateThread(nullptr, 0, SwapThread, args, 0, nullptr);
  if (th == nullptr) {
    delete args;
    FreeLibrary(pinned);
    return false;
  }
  CloseHandle(th);
  return true;
}

std::vector<SwapOption> ParseSwapLines(const std::string& lines) {
  std::vector<SwapOption> out;
  size_t pos = 0;
  while (pos < lines.size()) {
    size_t eol = lines.find('\n', pos);
    if (eol == std::string::npos) eol = lines.size();
    const std::string line = lines.substr(pos, eol - pos);
    pos = eol + 1;
    // 起点 \t 终点 \t 分差 \t 词
    size_t t1 = line.find('\t');
    if (t1 == std::string::npos) continue;
    size_t t2 = line.find('\t', t1 + 1);
    if (t2 == std::string::npos) continue;
    size_t t3 = line.find('\t', t2 + 1);
    if (t3 == std::string::npos) continue;
    SwapOption o;
    char* end = nullptr;
    const long s = std::strtol(line.c_str(), &end, 10);
    if (end != line.c_str() + t1) continue;
    const long e = std::strtol(line.c_str() + t1 + 1, &end, 10);
    if (end != line.c_str() + t2) continue;
    if (s < 0 || e <= s || e > 1000) continue;
    o.start = static_cast<int>(s);
    o.end = static_cast<int>(e);
    o.scored = line.compare(t2 + 1, t3 - t2 - 1, "-") != 0;
    o.text = line.substr(t3 + 1);
    if (o.text.empty()) continue;
    out.push_back(std::move(o));
  }
  return out;
}

std::vector<char32_t> ToScalars(const std::wstring& utf16) {
  std::vector<char32_t> out;
  out.reserve(utf16.size());
  for (size_t i = 0; i < utf16.size(); ++i) {
    const char32_t u = utf16[i];
    if (u >= 0xD800 && u <= 0xDBFF) {
      if (i + 1 < utf16.size() && utf16[i + 1] >= 0xDC00 && utf16[i + 1] <= 0xDFFF) {
        out.push_back(0x10000 + ((u - 0xD800) << 10) + (static_cast<char32_t>(utf16[i + 1]) - 0xDC00));
        ++i;
      } else {
        out.push_back(0xFFFD);
      }
    } else if (u >= 0xDC00 && u <= 0xDFFF) {
      out.push_back(0xFFFD);
    } else {
      out.push_back(u);
    }
  }
  return out;
}

std::string ScalarsToUtf8(const std::vector<char32_t>& scalars) {
  std::string out;
  out.reserve(scalars.size() * 3);
  for (char32_t c : scalars) {
    if (c < 0x80) {
      out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (c >> 6)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (c >> 12)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (c >> 18)));
      out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
  }
  return out;
}

std::wstring ScalarsToWide(const std::vector<char32_t>& scalars, size_t begin, size_t end) {
  std::wstring out;
  if (end > scalars.size()) end = scalars.size();
  for (size_t i = begin; i < end; ++i) {
    const char32_t c = scalars[i];
    if (c >= 0x10000) {
      const char32_t v = c - 0x10000;
      out.push_back(static_cast<wchar_t>(0xD800 + (v >> 10)));
      out.push_back(static_cast<wchar_t>(0xDC00 + (v & 0x3FF)));
    } else {
      out.push_back(static_cast<wchar_t>(c));
    }
  }
  return out;
}

std::wstring Utf8ToWideStr(const std::string& utf8) {
  if (utf8.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  if (n <= 0) return {};
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
  return out;
}

int Utf16Units(const std::vector<char32_t>& scalars, size_t begin, size_t end) noexcept {
  int n = 0;
  if (end > scalars.size()) end = scalars.size();
  for (size_t i = begin; i < end; ++i) n += scalars[i] >= 0x10000 ? 2 : 1;
  return n;
}

bool IsHan(char32_t c) noexcept { return c >= 0x4E00 && c <= 0x9FFF; }

}  // namespace suzu::win::tip
