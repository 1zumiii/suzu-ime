// SuzuSetup.exe：Suzu 安装程序（NSIS）调用的助手，负责安装生命周期里 NSIS 做不了的部分。
// 参照小狼毫的 NSIS + WeaselSetup.exe。NSIS 负责界面、解压、提权；这里负责：
//
//   stop      <安装目录>  暂停服务自启，请服务正常退出，再结束安装目录里残留的 Suzu 进程
//   migrate   <安装目录>  卸载 0.1.28 及以前的 MSI 版（不弹窗、不关其他程序、保留输入法注册）
//   install   <安装目录>  把 payload 里的 TIP 放到 tip\ 并注册
//   finish               把 Suzu 加入当前用户的输入法列表，恢复服务自启
//   uninstall <安装目录>  停服务，移出输入法列表，注销并删除 TIP
//
// 只结束 Suzu 自己的进程（按完整路径匹配安装目录），不碰任何其他程序。
// 退出码 0 表示成功。日志追加写到 %TEMP%\SuzuSetup.log。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <msi.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#include "server_lifecycle.h"
#include "tip_install.h"

namespace {

using suzu::win::server::ClearInstallHold;
using suzu::win::server::RequestServerShutdown;
using suzu::win::server::SetInstallHold;

// 与 MSI 版（windows/Installer/Package.wxs，已停用）的 UpgradeCode 一致
constexpr wchar_t kMsiUpgradeCode[] = L"{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D99}";
// 卸载旧 MSI 时冒充“升级”：旧 MSI 在 UPGRADINGPRODUCTCODE 非空时不注销 TIP、
// 不把 Suzu 移出输入法列表，用户的输入法设置原样保留。值本身无意义，只需非空。
constexpr wchar_t kNsisProductCode[] = L"{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7DA0}";

std::wstring TempPath(const wchar_t* name) {
  wchar_t buf[MAX_PATH];
  const DWORD n = GetTempPathW(MAX_PATH, buf);
  return std::wstring(buf, n) + name;
}

void Log(const wchar_t* fmt, ...) {
  SYSTEMTIME t;
  GetLocalTime(&t);
  std::fwprintf(stderr, L"%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  va_list ap;
  va_start(ap, fmt);
  std::vfwprintf(stderr, fmt, ap);
  va_end(ap);
  std::fwprintf(stderr, L"\n");
  std::fflush(stderr);
}

std::wstring Lower(std::wstring s) {
  for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
  return s;
}

std::wstring NormalizeDir(std::wstring dir) {
  while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/' || dir.back() == L'.')) dir.pop_back();
  return dir;
}

// 结束安装目录里的 SuzuServer.exe、SuzuSettings.exe。按完整路径判断，不会误伤同名的其他程序。
// 返回结束的进程数。
int KillSuzuProcesses(const std::wstring& install_dir) {
  const std::wstring prefix = Lower(NormalizeDir(install_dir)) + L"\\";
  int killed = 0;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return 0;
  PROCESSENTRY32W pe{sizeof(pe)};
  for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
    const std::wstring exe = Lower(pe.szExeFile);
    if (exe != L"suzuserver.exe" && exe != L"suzusettings.exe") continue;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
    if (p == nullptr) continue;
    wchar_t path[MAX_PATH * 2];
    DWORD len = static_cast<DWORD>(std::size(path));
    if (QueryFullProcessImageNameW(p, 0, path, &len) && Lower(std::wstring(path, len)).rfind(prefix, 0) == 0) {
      if (TerminateProcess(p, 1)) {
        WaitForSingleObject(p, 5000);
        killed++;
        Log(L"terminated %ls pid=%lu", pe.szExeFile, pe.th32ProcessID);
      }
    }
    CloseHandle(p);
  }
  CloseHandle(snap);
  return killed;
}

int CmdStop(const std::wstring& dir) {
  SetInstallHold();
  const int rc = RequestServerShutdown();
  Log(L"stop: shutdown request rc=%d", rc);
  KillSuzuProcesses(dir);
  return 0;
}

std::vector<std::wstring> RelatedMsiProducts() {
  std::vector<std::wstring> out;
  for (DWORD i = 0;; ++i) {
    wchar_t code[39]{};
    if (MsiEnumRelatedProductsW(kMsiUpgradeCode, 0, i, code) != ERROR_SUCCESS) break;
    out.emplace_back(code);
  }
  return out;
}

int RunMsiUninstall(const std::wstring& product, const std::wstring& dir) {
  wchar_t sys[MAX_PATH];
  GetSystemDirectoryW(sys, MAX_PATH);
  const std::wstring exe = std::wstring(sys) + L"\\msiexec.exe";
  const std::wstring log = TempPath((L"SuzuSetup-msi-" + product + L".log").c_str());
  // /qn 不出第二个进度窗口。DisableShutdown：Restart Manager 照常按完整路径检查占用，
  // 但不关闭任何程序（不用 Disable，那会退回按文件名匹配的旧式检测，把其他程序误报进来）。
  std::wstring cmd = L"\"" + exe + L"\" /x " + product +
                     L" /qn /norestart REBOOT=ReallySuppress MSIRESTARTMANAGERCONTROL=DisableShutdown"
                     L" UPGRADINGPRODUCTCODE=" + kNsisProductCode + L" /l*v \"" + log + L"\"";
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
    Log(L"migrate: cannot start msiexec error=%lu", GetLastError());
    return -1;
  }
  // 旧版服务端不认暂停标记，被输入法重新拉起时立刻结束它，免得它占住要删的文件
  const ULONGLONG deadline = GetTickCount64() + 10 * 60 * 1000;
  while (WaitForSingleObject(pi.hProcess, 200) == WAIT_TIMEOUT && GetTickCount64() < deadline) {
    KillSuzuProcesses(dir);
  }
  DWORD code = static_cast<DWORD>(-1);
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  Log(L"migrate: msiexec /x %ls exit=%lu log=%ls", product.c_str(), code, log.c_str());
  return static_cast<int>(code);
}

int CmdMigrate(const std::wstring& dir) {
  const std::vector<std::wstring> products = RelatedMsiProducts();
  if (products.empty()) {
    Log(L"migrate: no MSI install");
    return 0;
  }
  if (!suzu::win::setup::MoveLegacyTipsAside(dir)) Log(L"migrate: some legacy TIP could not be moved");
  for (const std::wstring& product : products) {
    const int rc = RunMsiUninstall(product, dir);
    // 3010：有文件要重启后才删（被占用的已挪走，正常不会出现）；1605：已经不在了
    if (rc != 0 && rc != ERROR_SUCCESS_REBOOT_REQUIRED && rc != ERROR_UNKNOWN_PRODUCT) return rc;
  }
  KillSuzuProcesses(dir);
  return 0;
}

// 把 Suzu 加入或移出当前用户的输入法列表（“设置 > 时间和语言 > 语言和区域”里中文下的键盘）。
// 只注册 TIP 时输入法不会出现在切换列表里，用户装完找不到。只添加，不设为默认输入法。
int SetImeListed(bool enable) {
  // 0804 = zh-CN；后两段是 SuzuTIP 的 CLSID 和语言配置 GUID（见 SuzuTIP/src/guids.h）。
  constexpr wchar_t kProfile[] =
      L"0804:{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D01}{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D02}";
  constexpr DWORD kIlotUninstall = 0x00000001;
  using InstallLayoutOrTipFn = BOOL(WINAPI*)(LPCWSTR, DWORD);
  HMODULE input = LoadLibraryExW(L"input.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (input == nullptr) return 2;
  auto fn = reinterpret_cast<InstallLayoutOrTipFn>(GetProcAddress(input, "InstallLayoutOrTip"));
  const BOOL ok = fn != nullptr && fn(kProfile, enable ? 0 : kIlotUninstall);
  FreeLibrary(input);
  return ok ? 0 : 1;
}

int CmdFinish() {
  const int rc = SetImeListed(true);
  Log(L"finish: add to input method list rc=%d", rc);
  ClearInstallHold();
  return 0;   // 加入列表失败不算安装失败：输入法已注册，用户可以在系统设置里手动添加
}

int CmdUninstall(const std::wstring& dir) {
  CmdStop(dir);
  Log(L"uninstall: remove from input method list rc=%d", SetImeListed(false));
  const int rc = suzu::win::setup::UninstallTip(dir);
  Log(L"uninstall: tip rc=%d", rc);
  return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  FILE* log = nullptr;
  _wfreopen_s(&log, TempPath(L"SuzuSetup.log").c_str(), L"a, ccs=UTF-8", stderr);
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argv == nullptr || argc < 2) return 87;
  const std::wstring cmd = argv[1];
  const std::wstring dir = argc > 2 ? NormalizeDir(argv[2]) : std::wstring();
  Log(L"=== %ls %ls", cmd.c_str(), dir.c_str());

  int rc = 87;
  if (cmd == L"finish") {
    rc = CmdFinish();
  } else if (dir.empty()) {
    Log(L"missing install dir");
  } else if (cmd == L"stop") {
    rc = CmdStop(dir);
  } else if (cmd == L"migrate") {
    rc = CmdMigrate(dir);
  } else if (cmd == L"install") {
    rc = suzu::win::setup::InstallTip(dir);
  } else if (cmd == L"uninstall") {
    rc = CmdUninstall(dir);
  }
  Log(L"=== %ls exit=%d", cmd.c_str(), rc);
  LocalFree(argv);
  return rc;
}
