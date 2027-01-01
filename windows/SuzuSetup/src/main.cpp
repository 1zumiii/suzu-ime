// SuzuSetup.exe：Suzu 安装程序（NSIS）调用的助手，负责安装生命周期里 NSIS 做不了的部分。
// 参照小狼毫的 NSIS + WeaselSetup.exe。NSIS 负责界面、解压、提权；这里负责：
//
//   prepare   <安装目录>  旧服务照常运行，用 next\ 里的新程序在后台预建词库索引
//   stop      <安装目录>  暂停服务自启，请服务正常退出，再结束安装目录里残留的 Suzu 进程
//   migrate   <安装目录>  卸载 0.1.28 及以前的 MSI 版（不弹窗、不关其他程序、保留输入法注册）
//   swap      <安装目录>  把 next\ 里的新文件换上，失败时退回旧版
//   clean     <安装目录>  删掉换下的旧文件
//   install   <安装目录>  把 payload 里的 TIP 放到 tip\ 并注册
//   finish               把 Suzu 加入当前用户的输入法列表，恢复服务自启
//   start     <安装目录>  启动服务，等词库索引建好、能打字了再返回
//   uninstall <安装目录>  停服务，移出输入法列表，注销并删除 TIP
//   run-as-user <程序> [参数…]  以当前登录用户（不提权）启动程序，用于安装后下载模型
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
#include <ole2.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlobj.h>

#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#include "server_lifecycle.h"
#include "swap_dir.h"
#include "tip_install.h"

namespace {

using suzu::win::server::ClearInstallHold;
using suzu::win::server::CreateInstallReadyEvent;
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

// 结束安装目录里的 SuzuServer.exe、suzu-voice.exe、SuzuSettings.exe。按完整路径判断，不会误伤同名的其他程序。
// 返回结束的进程数。覆盖安装时留着 SuzuMcp.exe，AI 应用的连接靠它保持；relay 为真（卸载）时一并结束。
int KillSuzuProcesses(const std::wstring& install_dir, bool relay = false) {
  const std::wstring prefix = Lower(NormalizeDir(install_dir)) + L"\\";
  int killed = 0;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return 0;
  PROCESSENTRY32W pe{sizeof(pe)};
  for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
    const std::wstring exe = Lower(pe.szExeFile);
    if (exe != L"suzuserver.exe" && exe != L"suzu-voice.exe" && exe != L"suzusettings.exe" && !(relay && exe == L"suzumcp.exe")) continue;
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

// 经 explorer 启动，服务不带管理员权限。等不到也不算安装失败：服务仍在后台准备。
int CmdStart(const std::wstring& dir) {
  HANDLE ready = CreateInstallReadyEvent();
  wchar_t win[MAX_PATH];
  GetWindowsDirectoryW(win, MAX_PATH);
  const std::wstring exe = std::wstring(win) + L"\\explorer.exe";
  std::wstring cmd = L"\"" + exe + L"\" \"" + dir + L"\\SuzuServer.exe\"";
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  const ULONGLONG t0 = GetTickCount64();
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    Log(L"start: cannot launch server error=%lu", GetLastError());
  } else {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    const DWORD w = ready != nullptr ? WaitForSingleObject(ready, 15000) : WAIT_FAILED;
    Log(L"start: server ready=%d after %llu ms", w == WAIT_OBJECT_0 ? 1 : 0, GetTickCount64() - t0);
  }
  if (ready != nullptr) CloseHandle(ready);
  return 0;
}

int CmdUninstall(const std::wstring& dir) {
  CmdStop(dir);   // 先挡住重新拉起、请服务自己退出，再强制结束剩下的
  KillSuzuProcesses(dir, /*relay=*/true);
  Log(L"uninstall: remove from input method list rc=%d", SetImeListed(false));
  const int rc = suzu::win::setup::UninstallTip(dir);
  Log(L"uninstall: tip rc=%d", rc);
  // 当前用户的 TSF 启用记录（移出列表后 TSF 不删）
  const LSTATUS hkcu = RegDeleteTreeW(
      HKEY_CURRENT_USER, L"Software\\Microsoft\\CTF\\TIP\\{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D01}");
  Log(L"uninstall: user tsf key rc=%ld", static_cast<long>(hkcu));
  return 0;
}

// 借桌面（explorer）的 Shell 对象启动程序，新进程继承 explorer 的普通用户令牌，不带管理员权限。
// 做法见 Raymond Chen《How can I launch an unelevated process from my elevated process》。
int RunAsUser(const std::wstring& file, const std::wstring& params) {
  HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (FAILED(hr)) return 1;
  int rc = 1;
  IShellWindows* windows = nullptr;
  IDispatch* desktop_disp = nullptr;
  IServiceProvider* sp = nullptr;
  IShellBrowser* browser = nullptr;
  IShellView* view = nullptr;
  IDispatch* bg = nullptr;
  IShellFolderViewDual* folder_view = nullptr;
  IDispatch* app_disp = nullptr;
  IShellDispatch2* shell = nullptr;
  do {
    hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows));
    if (FAILED(hr)) break;
    VARIANT loc;
    VariantInit(&loc);
    loc.vt = VT_I4;
    loc.lVal = CSIDL_DESKTOP;
    VARIANT empty;
    VariantInit(&empty);
    long hwnd = 0;
    hr = windows->FindWindowSW(&loc, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &desktop_disp);
    if (hr != S_OK || desktop_disp == nullptr) { hr = E_FAIL; break; }
    hr = desktop_disp->QueryInterface(IID_PPV_ARGS(&sp));
    if (FAILED(hr)) break;
    hr = sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser));
    if (FAILED(hr)) break;
    hr = browser->QueryActiveShellView(&view);
    if (FAILED(hr)) break;
    hr = view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&bg));
    if (FAILED(hr)) break;
    hr = bg->QueryInterface(IID_PPV_ARGS(&folder_view));
    if (FAILED(hr)) break;
    hr = folder_view->get_Application(&app_disp);
    if (FAILED(hr)) break;
    hr = app_disp->QueryInterface(IID_PPV_ARGS(&shell));
    if (FAILED(hr)) break;
    BSTR b_file = SysAllocString(file.c_str());
    VARIANT v_params, v_dir, v_op, v_show;
    VariantInit(&v_params);
    v_params.vt = VT_BSTR;
    v_params.bstrVal = SysAllocString(params.c_str());
    VariantInit(&v_dir);
    VariantInit(&v_op);
    v_op.vt = VT_BSTR;
    v_op.bstrVal = SysAllocString(L"open");
    VariantInit(&v_show);
    v_show.vt = VT_I4;
    v_show.lVal = SW_SHOWNORMAL;
    hr = shell->ShellExecute(b_file, v_params, v_dir, v_op, v_show);
    SysFreeString(b_file);
    VariantClear(&v_params);
    VariantClear(&v_op);
    if (SUCCEEDED(hr)) rc = 0;
  } while (false);
  Log(L"run-as-user hr=0x%08lx", static_cast<unsigned long>(hr));
  if (shell) shell->Release();
  if (app_disp) app_disp->Release();
  if (folder_view) folder_view->Release();
  if (bg) bg->Release();
  if (view) view->Release();
  if (browser) browser->Release();
  if (sp) sp->Release();
  if (desktop_disp) desktop_disp->Release();
  if (windows) windows->Release();
  CoUninitialize();
  return rc;
}

// 预建索引要用登录用户的词库目录，所以不提权启动。做不成也继续安装，新服务首次启动时再建。
int CmdPrepare(const std::wstring& dir) {
  HANDLE ready = CreateInstallReadyEvent();
  const ULONGLONG t0 = GetTickCount64();
  DWORD w = WAIT_FAILED;
  if (ready != nullptr) {
    if (RunAsUser(dir + L"\\next\\SuzuServer.exe", L"--prewarm \"" + dir + L"\"") == 0) {
      w = WaitForSingleObject(ready, 20000);
    }
    CloseHandle(ready);
  }
  Log(L"prepare: index ready=%d after %llu ms", w == WAIT_OBJECT_0 ? 1 : 0, GetTickCount64() - t0);
  return 0;
}

// 把 argv[from..] 重新拼成命令行参数（按 CommandLineToArgvW 的规则加引号）
std::wstring JoinArgs(wchar_t** argv, int argc, int from) {
  std::wstring out;
  for (int i = from; i < argc; ++i) {
    if (!out.empty()) out += L' ';
    const std::wstring a = argv[i];
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) {
      out += a;
      continue;
    }
    out += L'"';
    size_t slashes = 0;
    for (wchar_t c : a) {
      if (c == L'\\') {
        ++slashes;
        continue;
      }
      if (c == L'"') out.append(slashes * 2 + 1, L'\\');
      else out.append(slashes, L'\\');
      slashes = 0;
      out += c;
    }
    out.append(slashes * 2, L'\\');
    out += L'"';
  }
  return out;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  FILE* log = nullptr;
  _wfreopen_s(&log, TempPath(L"SuzuSetup.log").c_str(), L"a, ccs=UTF-8", stderr);
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argv == nullptr || argc < 2) return 87;
  const std::wstring cmd = argv[1];
  if (cmd == L"run-as-user") {
    const std::wstring params = JoinArgs(argv, argc, 3);
    Log(L"=== run-as-user %ls %ls", argc > 2 ? argv[2] : L"", params.c_str());
    const int rc = argc > 2 ? RunAsUser(argv[2], params) : 87;
    LocalFree(argv);
    return rc;
  }
  const std::wstring dir = argc > 2 ? NormalizeDir(argv[2]) : std::wstring();
  Log(L"=== %ls %ls", cmd.c_str(), dir.c_str());

  int rc = 87;
  if (cmd == L"finish") {
    rc = CmdFinish();
  } else if (dir.empty()) {
    Log(L"missing install dir");
  } else if (cmd == L"prepare") {
    rc = CmdPrepare(dir);
  } else if (cmd == L"swap") {
    rc = suzu::win::setup::SwapInNext(dir) ? 0 : 1;
    if (rc != 0) ClearInstallHold();   // 旧版已原样退回，让它能重新启动
  } else if (cmd == L"clean") {
    suzu::win::setup::CleanSwapLeftovers(dir);
    rc = 0;
  } else if (cmd == L"stop") {
    rc = CmdStop(dir);
  } else if (cmd == L"migrate") {
    rc = CmdMigrate(dir);
  } else if (cmd == L"install") {
    rc = suzu::win::setup::InstallTip(dir);
  } else if (cmd == L"start") {
    rc = CmdStart(dir);
  } else if (cmd == L"uninstall") {
    rc = CmdUninstall(dir);
  }
  Log(L"=== %ls exit=%d", cmd.c_str(), rc);
  LocalFree(argv);
  return rc;
}
