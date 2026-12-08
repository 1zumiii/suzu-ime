#include "tip_install.h"

#include <windows.h>

#include <cstdio>
#include <vector>

namespace suzu::win::server {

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

// 安装器传 "[INSTALLFOLDER]."：目录名以反斜杠结尾时，命令行里的 \" 会被当成转义引号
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

}  // namespace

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

int RunInstallTip(const std::wstring& install_dir_arg, bool do_register) {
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
    // TIP 没变时不动它：已打开的程序不会出现新旧两份 DLL，也不留下 .old 文件
    if (!SameFileContent(payload, live) && !ReplaceFileInUse(payload, live)) {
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
    // 0.1.25 及以前由 MSI 直接安装 <arch>\SuzuTIP.dll。升级时旧产品被卸载，它的 InstallValidate
    // 发现这个文件被输入法宿主占用，会弹出占用对话框，静默模式下还会自动关闭这些程序。
    // MajorUpgrade 排在 InstallExecute 之后，这里先把它挪开，旧产品卸载时就找不到占用。
    const std::wstring legacy = Join(dir, a.name) + L"\\SuzuTIP.dll";
    CleanStaleOldFiles(legacy);
    if (!RemoveFileInUse(legacy)) {
      std::fwprintf(stderr, L"[suzu_tip] cannot move legacy %ls error=%lu\n", legacy.c_str(), GetLastError());
      failures++;
    }
  }
  return failures == 0 ? 0 : 1;
}

int RunRollbackTip(const std::wstring& install_dir_arg, bool do_register) {
  const std::wstring dir = install_dir_arg.empty() ? DefaultInstallDir() : install_dir_arg;
  int failures = 0;
  for (const Arch& a : kArches) {
    // 只还原从旧结构升级时挪开的 <arch>\SuzuTIP.dll：旧产品仍在，它的文件和注册要回到原样。
    // 新结构之间升级失败时 tip\ 下留新版 TIP，旧版 SuzuServer 仍接受它的协议版本。
    const std::wstring legacy = Join(dir, a.name) + L"\\SuzuTIP.dll";
    if (Exists(legacy)) continue;
    for (int i = kOldSlots - 1; i >= 0; --i) {
      const std::wstring old = OldName(legacy, i);
      if (!Exists(old)) continue;
      if (!MoveFileExW(old.c_str(), legacy.c_str(), 0)) {
        failures++;
        break;
      }
      if (do_register) RunRegsvr32(a.wow64, false, legacy);
      // 旧结构没有 tip\，删掉这次复制进去的文件（注册已指回旧路径）
      const std::wstring live_dir = Join(dir, L"tip\\") + a.name;
      RemoveFileInUse(live_dir + L"\\SuzuTIP.dll");
      RemoveDirectoryW(live_dir.c_str());
      break;
    }
  }
  RemoveDirectoryW(Join(dir, L"tip").c_str());
  return failures == 0 ? 0 : 1;
}

int RunUninstallTip(const std::wstring& install_dir_arg, bool do_register) {
  const std::wstring dir = install_dir_arg.empty() ? DefaultInstallDir() : install_dir_arg;
  int failures = 0;
  for (const Arch& a : kArches) {
    // 从旧结构升级时挪开的文件，宿主早已退出的话这里删掉
    const std::wstring legacy_dir = Join(dir, a.name);
    CleanStaleOldFiles(legacy_dir + L"\\SuzuTIP.dll");
    RemoveDirectoryW(legacy_dir.c_str());
    const std::wstring live_dir = Join(dir, L"tip\\") + a.name;
    const std::wstring live = live_dir + L"\\SuzuTIP.dll";
    if (do_register && Exists(live)) RunRegsvr32(a.wow64, true, live);   // 注销失败不影响删除
    CleanStaleOldFiles(live);
    if (!RemoveFileInUse(live)) failures++;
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

}  // namespace suzu::win::server
