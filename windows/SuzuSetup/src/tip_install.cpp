#include "tip_install.h"

#include <windows.h>

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace suzu::win::setup {

namespace {

constexpr int kOldSlots = 10;   // 与小狼毫相同：.old.0 到 .old.9

std::wstring OldName(const std::wstring& path, int i) {
  return path + L".old." + std::to_wstring(i);
}

bool Exists(const std::wstring& path) {
  return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// 把 path 改名为第一个可用的 .old.N，并登记重启后删除（需要管理员权限；没有权限时只改名，
// 下次安装由 CleanStaleOldFiles 清掉）。
bool MoveAside(const std::wstring& path) {
  for (int i = 0; i < kOldSlots; ++i) {
    const std::wstring old = OldName(path, i);
    if (MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
      MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
      return true;
    }
  }
  return false;
}

std::wstring DefaultInstallDir() {
  wchar_t buf[MAX_PATH * 2];
  const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
  std::wstring p(buf, n);
  const size_t slash = p.find_last_of(L"\\/");
  return slash == std::wstring::npos ? std::wstring(L".") : p.substr(0, slash);
}

// 调用方可能传 "C:\dir\." 或带结尾反斜杠的目录（命令行里 \" 会被当成转义引号）
std::wstring Join(std::wstring dir, const wchar_t* tail) {
  while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
  return dir + L"\\" + tail;
}

// 运行 regsvr32 /s [/u] dll，等它结束。返回 regsvr32 的退出码，启动失败返回 -1。
int RunRegsvr32(bool wow64, bool unregister, const std::wstring& dll) {
  wchar_t win[MAX_PATH];
  if (GetWindowsDirectoryW(win, MAX_PATH) == 0) return -1;
  const std::wstring exe = std::wstring(win) + (wow64 ? L"\\SysWOW64\\regsvr32.exe" : L"\\System32\\regsvr32.exe");
  std::wstring cmd = L"\"" + exe + L"\" /s " + (unregister ? L"/u " : L"") + L"\"" + dll + L"\"";
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
    return -1;
  }
  WaitForSingleObject(pi.hProcess, 60000);
  DWORD code = static_cast<DWORD>(-1);
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return static_cast<int>(code);
}

struct Arch {
  const wchar_t* name;
  bool wow64;   // 32 位 DLL 用 SysWOW64 下的 regsvr32 注册
};
constexpr Arch kArches[] = {{L"x64", false}, {L"x86", true}};

// 与外壳的 IsCoreFileName（SuzuTIP/src/core_store.cpp）相同。
bool IsCoreFileName(std::wstring_view name) {
  constexpr std::wstring_view kPrefix = L"SuzuTipCore-", kSuffix = L".dll";
  if (name.size() != kPrefix.size() + 12 + kSuffix.size() || name.substr(0, kPrefix.size()) != kPrefix ||
      name.substr(kPrefix.size() + 12) != kSuffix) {
    return false;
  }
  return name.substr(kPrefix.size(), 12).find_first_not_of(L"0123456789abcdef") == std::wstring_view::npos;
}

struct TipConfig {
  std::wstring current, previous;
  bool hot_switch = false;
};

TipConfig ReadTipConfig(const std::wstring& path) {
  TipConfig out;
  const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return out;
  char buf[1024];
  DWORD got = 0;
  if (!ReadFile(h, buf, sizeof(buf), &got, nullptr)) got = 0;
  CloseHandle(h);
  std::string_view text(buf, got);
  while (!text.empty()) {
    const size_t eol = text.find('\n');
    std::string_view line = text.substr(0, eol);
    text = eol == std::string_view::npos ? std::string_view() : text.substr(eol + 1);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    const std::string_view key = line.substr(0, eq), value = line.substr(eq + 1);
    const std::wstring name(value.begin(), value.end());
    if (key == "current" && IsCoreFileName(name)) out.current = name;
    if (key == "previous" && IsCoreFileName(name)) out.previous = name;
    if (key == "hot_switch") out.hot_switch = value == "1";
  }
  return out;
}

// 写到旁边再改名换上：外壳读到的要么是旧内容，要么是新内容。
bool WriteTipConfig(const std::wstring& path, const TipConfig& c) {
  std::string text;
  auto add = [&text](const char* key, const std::wstring& value) {
    if (value.empty()) return;
    text += key;
    for (const wchar_t ch : value) text.push_back(static_cast<char>(ch));  // 名字只有 ASCII
    text += "\r\n";
  };
  add("current=", c.current);
  add("previous=", c.previous);
  add("hot_switch=", c.hot_switch ? L"1" : L"0");
  const std::wstring tmp = path + L".new";
  const HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD put = 0;
  const bool ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &put, nullptr) && put == text.size() &&
                  FlushFileBuffers(h);
  CloseHandle(h);
  if (!ok) return false;
  for (int i = 0; i < 20; ++i) {  // 可能正好有软件在读
    if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    Sleep(50);
  }
  return false;
}

// 目录里的内核文件，以及被占用时改名留下的 SuzuTipCore-*.dll.old.N。
std::vector<std::wstring> ListCoreFiles(const std::wstring& dir) {
  std::vector<std::wstring> out;
  WIN32_FIND_DATAW fd;
  const HANDLE h = FindFirstFileW((dir + L"\\SuzuTipCore-*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return out;
  do {
    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) out.push_back(fd.cFileName);
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  return out;
}

// 放好内核，再改 current.txt。返回 false 时 current.txt 没动，软件继续用原来的内核。
bool InstallCore(const std::wstring& payload_dir, const std::wstring& live_dir) {
  const TipConfig want = ReadTipConfig(payload_dir + L"\\current.txt");
  if (want.current.empty()) return false;
  const std::wstring src = payload_dir + L"\\" + want.current, dst = live_dir + L"\\" + want.current;
  if (!Exists(src)) return false;
  if (!SameFileContent(src, dst)) {
    // 同名而内容不同只可能是上次没写完。先写到旁边，写全了再换上正式名字。
    const std::wstring tmp = dst + L".new";
    if (!CopyFileW(src.c_str(), tmp.c_str(), FALSE)) return false;
    if (!RemoveFileInUse(dst) || !MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_WRITE_THROUGH)) {
      DeleteFileW(tmp.c_str());
      return false;
    }
  }
  const std::wstring config = live_dir + L"\\current.txt";
  const TipConfig had = ReadTipConfig(config);
  TipConfig next = want;
  next.previous = had.current != want.current ? had.current : had.previous;
  if (!next.previous.empty() && !Exists(live_dir + L"\\" + next.previous)) next.previous.clear();
  // 内容没变就不动它：修改时间一变，每个软件都要重读一次
  if (had.current != next.current || had.previous != next.previous || had.hot_switch != next.hot_switch) {
    if (!WriteTipConfig(config, next)) return false;
  }
  // 更早的内核：没被占用的删掉，占用的留到下次
  for (const std::wstring& name : ListCoreFiles(live_dir)) {
    if (name != next.current && name != next.previous) DeleteFileW((live_dir + L"\\" + name).c_str());
  }
  return true;
}

}  // namespace

int ShellNumber(const std::wstring& dll) {
  DWORD ignored = 0;
  const DWORD size = GetFileVersionInfoSizeW(dll.c_str(), &ignored);
  if (size == 0) return 0;
  std::vector<BYTE> data(size);
  VS_FIXEDFILEINFO* info = nullptr;
  UINT len = 0;
  if (!GetFileVersionInfoW(dll.c_str(), 0, size, data.data()) ||
      !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || info == nullptr ||
      len < sizeof(*info)) {
    return 0;
  }
  return HIWORD(info->dwFileVersionMS);
}

bool ReplaceFileInUse(const std::wstring& src, const std::wstring& dst) {
  if (CopyFileW(src.c_str(), dst.c_str(), FALSE)) return true;
  if (!Exists(dst) || !MoveAside(dst)) return false;
  return CopyFileW(src.c_str(), dst.c_str(), FALSE) != FALSE;
}

bool RemoveFileInUse(const std::wstring& path) {
  if (!Exists(path)) return true;
  if (DeleteFileW(path.c_str())) return true;
  return MoveAside(path);
}

int CleanStaleOldFiles(const std::wstring& dst) {
  int busy = 0;
  for (int i = 0; i < kOldSlots; ++i) {
    const std::wstring old = OldName(dst, i);
    if (Exists(old) && !DeleteFileW(old.c_str())) busy++;
  }
  return busy;
}

bool SameFileContent(const std::wstring& a, const std::wstring& b) {
  auto read = [](const std::wstring& p, std::vector<char>& out) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart < (64LL << 20);
    if (ok) {
      out.resize(static_cast<size_t>(size.QuadPart));
      DWORD got = 0;
      ok = out.empty() || (ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &got, nullptr) && got == out.size());
    }
    CloseHandle(h);
    return ok;
  };
  std::vector<char> x, y;
  return read(a, x) && read(b, y) && x == y;
}

bool MoveLegacyTipsAside(const std::wstring& install_dir) {
  bool ok = true;
  for (const Arch& a : kArches) {
    const std::wstring legacy = Join(install_dir, a.name) + L"\\SuzuTIP.dll";
    CleanStaleOldFiles(legacy);
    if (!RemoveFileInUse(legacy)) {
      std::fwprintf(stderr, L"[suzu_tip] cannot move legacy %ls error=%lu\n", legacy.c_str(), GetLastError());
      ok = false;
    }
  }
  return ok;
}

int InstallTip(const std::wstring& install_dir_arg, bool do_register) {
  const std::wstring dir = install_dir_arg.empty() ? DefaultInstallDir() : install_dir_arg;
  int failures = 0;
  for (const Arch& a : kArches) {
    const std::wstring payload = Join(dir, L"payload\\") + a.name + L"\\SuzuTIP.dll";
    const std::wstring live_dir = Join(dir, L"tip\\") + a.name;
    const std::wstring live = live_dir + L"\\SuzuTIP.dll";
    if (!Exists(payload)) {
      std::fwprintf(stderr, L"[suzu_tip] missing payload %ls\n", payload.c_str());
      failures++;
      continue;
    }
    CreateDirectoryW(Join(dir, L"tip").c_str(), nullptr);
    CreateDirectoryW(live_dir.c_str(), nullptr);
    CleanStaleOldFiles(live);
    if (!InstallCore(Join(dir, L"payload\\") + a.name, live_dir)) {
      std::fwprintf(stderr, L"[suzu_tip] install core failed %ls error=%lu\n", live_dir.c_str(), GetLastError());
      failures++;
      continue;
    }
    // 外壳只在编号变大时替换。重新编译会让内容不同，但功能没变，换了它软件反而要重启。
    if ((!Exists(live) || ShellNumber(payload) > ShellNumber(live)) && !ReplaceFileInUse(payload, live)) {
      std::fwprintf(stderr, L"[suzu_tip] replace failed %ls error=%lu\n", live.c_str(), GetLastError());
      failures++;
      continue;
    }
    if (do_register) {
      const int rc = RunRegsvr32(a.wow64, false, live);
      if (rc != 0) {
        std::fwprintf(stderr, L"[suzu_tip] regsvr32 %ls exit=%d\n", live.c_str(), rc);
        failures++;
        continue;
      }
    }
    // 旧结构的 <arch>\SuzuTIP.dll（迁移时已挪开的 .old 文件，宿主退出后能删掉）
    const std::wstring legacy_dir = Join(dir, a.name);
    const std::wstring legacy = legacy_dir + L"\\SuzuTIP.dll";
    CleanStaleOldFiles(legacy);
    if (!RemoveFileInUse(legacy)) failures++;
    RemoveDirectoryW(legacy_dir.c_str());
  }
  return failures == 0 ? 0 : 1;
}

int UninstallTip(const std::wstring& install_dir_arg, bool do_register) {
  const std::wstring dir = install_dir_arg.empty() ? DefaultInstallDir() : install_dir_arg;
  int failures = 0;
  for (const Arch& a : kArches) {
    const std::wstring legacy_dir = Join(dir, a.name);
    CleanStaleOldFiles(legacy_dir + L"\\SuzuTIP.dll");
    RemoveDirectoryW(legacy_dir.c_str());
    const std::wstring live_dir = Join(dir, L"tip\\") + a.name;
    const std::wstring live = live_dir + L"\\SuzuTIP.dll";
    if (do_register && Exists(live)) RunRegsvr32(a.wow64, true, live);   // 注销失败不影响删除
    CleanStaleOldFiles(live);
    if (!RemoveFileInUse(live)) failures++;
    DeleteFileW((live_dir + L"\\current.txt").c_str());
    DeleteFileW((live_dir + L"\\current.txt.new").c_str());
    for (const std::wstring& name : ListCoreFiles(live_dir)) {
      const std::wstring path = live_dir + L"\\" + name;
      if (IsCoreFileName(name)) {
        if (!RemoveFileInUse(path)) failures++;
      } else if (!DeleteFileW(path.c_str())) {
        MoveFileExW(path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
      }
    }
    // 目录里只剩登记了重启删除的 .old 文件时删不掉，同样登记重启后删除（排在文件之后）
    if (!RemoveDirectoryW(live_dir.c_str()) && Exists(live_dir)) {
      MoveFileExW(live_dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
  }
  const std::wstring tip_dir = Join(dir, L"tip");
  if (!RemoveDirectoryW(tip_dir.c_str()) && Exists(tip_dir)) {
    MoveFileExW(tip_dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
  }
  return failures == 0 ? 0 : 1;
}

}  // namespace suzu::win::setup