#include "tray_icon.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstring>
#include <memory>
#include <string>
#include <utility>

#include "resource_ids.h"
#include "suzu_core.h"

namespace suzu::win::server {

namespace {

constexpr wchar_t kTrayWndClass[] = L"SuzuServerTrayHostWindow";
constexpr UINT kWmTrayIcon = WM_APP + 101;
constexpr UINT kTrayIconId = 1;
// lparam 是 new 出来的 std::pair<std::wstring, std::wstring>（标题、正文），窗口过程负责释放
constexpr UINT kWmShowNotification = WM_APP + 102;
constexpr UINT kWmAsciiMode = WM_APP + 103;  // wparam 非零为英文

constexpr UINT kCmdOpenSettings = 1001;
constexpr UINT kCmdSync = 1003;
constexpr UINT kCmdOpenUserDir = 1004;
constexpr UINT kCmdToggleAsciiMode = 1006;
constexpr UINT kCmdToggleTraditionalization = 1007;
constexpr UINT kCmdToggleAsciiPunct = 1008;
constexpr UINT kCmdToggleAi = 1009;
constexpr UINT kCmdRestoreAi = 1010;
constexpr UINT kCmdAiStatusLabel = 1011;

struct TrayState {
  TrayCallbacks* callbacks = nullptr;
  NOTIFYICONDATAW nid{};
  HICON custom_icon = nullptr;
  bool icon_added = false;
  bool warning = false;
  bool ascii = false;
  UINT taskbar_created_msg = 0;
  // 托盘单击和双击都打开设置；双击会先后收到 UP、DBLCLK、UP，只认第一下。
  ULONGLONG last_open_ms = 0;
};

bool IsTaskbarLightTheme() noexcept {
  HKEY key = nullptr;
  if (RegOpenKeyExW(
          HKEY_CURRENT_USER,
          L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
          0, KEY_READ, &key) != ERROR_SUCCESS) {
    return false;
  }
  DWORD val = 0;
  DWORD sz = sizeof(val);
  DWORD type = 0;
  const LONG rc = RegQueryValueExW(key, L"SystemUsesLightTheme", nullptr, &type,
                                   reinterpret_cast<LPBYTE>(&val), &sz);
  RegCloseKey(key);
  return rc == ERROR_SUCCESS && type == REG_DWORD && val != 0;
}

// 按任务栏所在显示器的真实 DPI 计算系统托盘图标像素尺寸（100%=16, 125%=20, 150%=24, 200%=32）。
int ResolveTrayIconPixels() noexcept {
  int px = GetSystemMetrics(SM_CXSMICON);
  if (HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr)) {
    const UINT d = GetDpiForWindow(taskbar);
    if (d >= 48) {
      const int dpi_px = MulDiv(16, static_cast<int>(d), 96);
      if (dpi_px > px) px = dpi_px;
    }
  }
  return px >= 16 ? px : 16;
}

// 从 exe 资源加载托盘图标：中文是“铃”，英文是“音”，各按任务栏深浅色选一张，
// 并按真实高分屏任务栏像素尺寸从 ico 里精确匹配对应分辨率，避免 16px 被拉伸发糊。
HICON LoadSuzuTrayIcon(bool ascii) noexcept {
  const int px = ResolveTrayIconPixels();
  const bool light = IsTaskbarLightTheme();
  const WORD res_id = ascii ? (light ? IDI_SUZU_TRAY_EN_LIGHT : IDI_SUZU_TRAY_EN_DARK)
                            : (light ? IDI_SUZU_TRAY_LIGHT : IDI_SUZU_TRAY_DARK);
  HICON icon = static_cast<HICON>(LoadImageW(
      GetModuleHandleW(nullptr), MAKEINTRESOURCEW(res_id), IMAGE_ICON,
      px, px, LR_DEFAULTCOLOR));
  if (!icon) {
    icon = static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_SUZU), IMAGE_ICON,
        px, px, LR_DEFAULTCOLOR));
  }
  return icon;
}

void SetTip(NOTIFYICONDATAW& nid, bool ascii) {
  wcsncpy_s(nid.szTip, ascii ? L"Suzu 输入法 · 英文（点击打开设置）" : L"Suzu 输入法 · 中文（点击打开设置）",
            _TRUNCATE);
}

// 任务栏深浅色或中英状态变了，换图标和提示。
void RefreshTrayIcon(TrayState* st) {
  if (!st || !st->icon_added) return;
  HICON next_icon = LoadSuzuTrayIcon(st->ascii);
  if (!next_icon) return;
  st->nid.hIcon = next_icon;
  // 用了 NOTIFYICON_VERSION_4，不带 NIF_SHOWTIP 系统不显示提示
  st->nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
  SetTip(st->nid, st->ascii);
  Shell_NotifyIconW(NIM_MODIFY, &st->nid);
  if (st->custom_icon) {
    DestroyIcon(st->custom_icon);
  }
  st->custom_icon = next_icon;
}

void AddTrayIcon(HWND hwnd, TrayState* st) {
  if (!st) return;
  if (!st->custom_icon) {
    st->custom_icon = LoadSuzuTrayIcon(st->ascii);
  }
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = hwnd;
  nid.uID = kTrayIconId;
  nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
  nid.uCallbackMessage = kWmTrayIcon;
  nid.hIcon = st->custom_icon
                  ? st->custom_icon
                  : LoadIconW(nullptr, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
  SetTip(nid, st->ascii);
  if (Shell_NotifyIconW(NIM_ADD, &nid)) {
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    st->nid = nid;
    st->icon_added = true;
  }
}

const wchar_t* AiStatusLabel(const TrayMenuState& ms) noexcept {
  if (!ms.has_ai_status) return L"AI 重排：未就绪";
  switch (ms.ai_state) {
    case SUZU_AI_READY:
      return L"AI 重排：已就绪";
    case SUZU_AI_LOADING:
      return L"AI 重排：加载中…";
    case SUZU_AI_DISABLED:
      return L"AI 重排：已关闭";
    case SUZU_AI_BUSY:
      return L"AI 重排：已暂停";
    case SUZU_AI_TRIPPED:
      return ms.trip_reason == SUZU_TRIP_STALLED ? L"AI 重排：推理无响应"
                                                 : L"AI 重排：出错，已暂停";
    case SUZU_AI_NO_MODEL:
    default:
      return L"AI 重排：未加载";
  }
}

void ShowContextMenu(HWND hwnd, TrayState* st) {
  HMENU menu = CreatePopupMenu();
  if (!menu) return;

  TrayMenuState ms{};
  if (st && st->callbacks && st->callbacks->query_menu_state) {
    ms = st->callbacks->query_menu_state();
  }

  const UINT sess_flags = MF_STRING | (ms.has_session ? 0u : MF_GRAYED);
  AppendMenuW(menu, sess_flags, kCmdToggleAsciiMode,
              ms.ascii_mode ? L"切换为中文输入" : L"切换为英文输入");
  AppendMenuW(menu, sess_flags, kCmdToggleTraditionalization,
              ms.traditionalization ? L"切换为简体中文" : L"切换为繁体中文");
  AppendMenuW(menu, sess_flags, kCmdToggleAsciiPunct,
              ms.ascii_punct ? L"切换为中文标点" : L"切换为英文标点");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

  AppendMenuW(menu, MF_STRING | MF_GRAYED, kCmdAiStatusLabel,
              AiStatusLabel(ms));
  if (ms.has_ai_status) {
    if (ms.ai_state == SUZU_AI_TRIPPED) {
      const bool stalled = ms.trip_reason == SUZU_TRIP_STALLED;
      AppendMenuW(menu, MF_STRING | (stalled ? MF_GRAYED : 0u), kCmdRestoreAi,
                  stalled ? L"AI 推理无响应" : L"恢复 AI 重排");
    } else {
      const bool disabled = ms.ai_state == SUZU_AI_DISABLED;
      AppendMenuW(menu, MF_STRING, kCmdToggleAi,
                  disabled ? L"开启 AI 重排" : L"关闭 AI 重排");
    }
  }
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

  AppendMenuW(menu, MF_STRING, kCmdOpenSettings, L"打开 Suzu 设置…");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kCmdSync, L"同步用户词库");
  AppendMenuW(menu, MF_STRING, kCmdOpenUserDir, L"打开用户数据目录");
  // 不提供“退出服务”：TIP 下次按键会自动拉起服务，退不掉，反而让人以为输入法关了。
  // 关机、注销走 on_session_end，安装与卸载由 SuzuSetup stop 结束服务。
  SetMenuDefaultItem(menu, kCmdOpenSettings, FALSE);

  POINT pt{};
  GetCursorPos(&pt);
  SetForegroundWindow(hwnd);
  TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd,
                 nullptr);
  PostMessageW(hwnd, WM_NULL, 0, 0);
  DestroyMenu(menu);
}

LRESULT CALLBACK TrayWndProc(HWND hwnd,
                             UINT msg,
                             WPARAM wparam,
                             LPARAM lparam) {
  auto* st = reinterpret_cast<TrayState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    return TRUE;
  }

  if (st != nullptr && st->taskbar_created_msg != 0 &&
      msg == st->taskbar_created_msg) {
    AddTrayIcon(hwnd, st);
    return 0;
  }

  if (msg == WM_SETTINGCHANGE && st != nullptr && lparam != 0 &&
      wcscmp(reinterpret_cast<LPCWSTR>(lparam), L"ImmersiveColorSet") == 0) {
    RefreshTrayIcon(st);
    return 0;
  }

  switch (msg) {
    case kWmTrayIcon: {
      const UINT ev = LOWORD(lparam);
      if (ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK) {
        const ULONGLONG now = GetTickCount64();
        if (st && st->callbacks && st->callbacks->on_open_settings &&
            now - st->last_open_ms > 2ull * GetDoubleClickTime()) {
          st->last_open_ms = now;
          st->callbacks->on_open_settings();
        }
      } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
        ShowContextMenu(hwnd, st);
      } else if (ev == NIN_BALLOONUSERCLICK) {
        if (st && st->warning && st->callbacks && st->callbacks->on_open_settings) {
          st->callbacks->on_open_settings();
        } else if (st && st->callbacks && st->callbacks->on_notification_click) {
          st->callbacks->on_notification_click();
        }
      }
      return 0;
    }
    case kWmAsciiMode:
      if (st && st->ascii != (wparam != 0)) {
        st->ascii = wparam != 0;
        RefreshTrayIcon(st);
      }
      return 0;
    case kWmShowNotification: {
      std::unique_ptr<std::pair<std::wstring, std::wstring>> note(
          reinterpret_cast<std::pair<std::wstring, std::wstring>*>(lparam));
      if (st && st->icon_added && note) {
        NOTIFYICONDATAW nid = st->nid;
        nid.uFlags = NIF_INFO;
        wcsncpy_s(nid.szInfoTitle, note->first.c_str(), _TRUNCATE);
        wcsncpy_s(nid.szInfo, note->second.c_str(), _TRUNCATE);
        st->warning = wparam != 0;
        nid.dwInfoFlags = (st->warning ? NIIF_WARNING : NIIF_INFO) | NIIF_RESPECT_QUIET_TIME;
        Shell_NotifyIconW(NIM_MODIFY, &nid);
      }
      return 0;
    }
    case WM_COMMAND: {
      if (!st || !st->callbacks) return 0;
      switch (LOWORD(wparam)) {
        case kCmdToggleAsciiMode:
          if (st->callbacks->on_toggle_ascii_mode) {
            st->callbacks->on_toggle_ascii_mode();
          }
          break;
        case kCmdToggleTraditionalization:
          if (st->callbacks->on_toggle_traditionalization) {
            st->callbacks->on_toggle_traditionalization();
          }
          break;
        case kCmdToggleAsciiPunct:
          if (st->callbacks->on_toggle_ascii_punct) {
            st->callbacks->on_toggle_ascii_punct();
          }
          break;
        case kCmdToggleAi:
          if (st->callbacks->on_toggle_ai) st->callbacks->on_toggle_ai();
          break;
        case kCmdRestoreAi:
          if (st->callbacks->on_restore_ai) st->callbacks->on_restore_ai();
          break;
        case kCmdOpenSettings:
          if (st->callbacks->on_open_settings) st->callbacks->on_open_settings();
          break;
        case kCmdSync:
          if (st->callbacks->on_sync) st->callbacks->on_sync();
          break;
        case kCmdOpenUserDir:
          if (st->callbacks->on_open_user_dir) st->callbacks->on_open_user_dir();
          break;
      }
      return 0;
    }
    case WM_QUERYENDSESSION:
      return TRUE;
    case WM_ENDSESSION:
      // wparam 为 TRUE 表示会话确实要结束（关机、重启、注销）。
      if (wparam != FALSE && st && st->callbacks &&
          st->callbacks->on_session_end) {
        st->callbacks->on_session_end();
      }
      return 0;
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      if (st && st->icon_added) {
        Shell_NotifyIconW(NIM_DELETE, &st->nid);
        st->icon_added = false;
      }
      if (st && st->custom_icon) {
        DestroyIcon(st->custom_icon);
        st->custom_icon = nullptr;
      }
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace

TrayIcon::~TrayIcon() { Stop(); }

void TrayIcon::Start(TrayCallbacks callbacks) {
  if (started_) return;
  callbacks_ = std::move(callbacks);
  started_ = true;
  thread_ = std::thread(&TrayIcon::ThreadProc, this);
}

void TrayIcon::Stop() {
  if (!started_) return;
  stop_requested_.store(true);
  if (HWND hwnd = static_cast<HWND>(hwnd_.load())) {
    // 右键菜单开着时托盘线程在菜单的模态循环里，先让菜单收起。
    PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
  }
  // 窗口还没建好时，托盘线程建好后会看到 stop_requested_ 自行退出。
  if (thread_.joinable()) {
    thread_.join();
  }
  hwnd_.store(nullptr);
  started_ = false;
}

void TrayIcon::NotifyLoadFailure() {
  // 首次加载可能早于托盘窗口创建，窗口就绪后补发一次。
  pending_failure_.store(true);
  if (hwnd_.load() && pending_failure_.exchange(false))
    ShowNotification(L"Suzu 无法应用更改", L"请在“高级与诊断”中查看运行状态和日志。", true);
}

void TrayIcon::SetAsciiMode(bool ascii) {
  ascii_.store(ascii);
  if (HWND hwnd = static_cast<HWND>(hwnd_.load())) PostMessageW(hwnd, kWmAsciiMode, ascii ? 1 : 0, 0);
}

void TrayIcon::ShowNotification(const std::wstring& title, const std::wstring& text, bool warning) {
  HWND hwnd = static_cast<HWND>(hwnd_.load());
  if (!hwnd) return;
  auto* note = new std::pair<std::wstring, std::wstring>(title, text);
  if (!PostMessageW(hwnd, kWmShowNotification, warning ? 1 : 0, reinterpret_cast<LPARAM>(note))) {
    delete note;
  }
}

void TrayIcon::ThreadProc() {
  HINSTANCE hinst = GetModuleHandleW(nullptr);
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = &TrayWndProc;
  wc.hInstance = hinst;
  wc.lpszClassName = kTrayWndClass;
  RegisterClassExW(&wc);

  TrayState state{};
  state.callbacks = &callbacks_;
  state.taskbar_created_msg = RegisterWindowMessageW(L"TaskbarCreated");

  HWND hwnd = CreateWindowExW(0, kTrayWndClass, L"SuzuTray", 0, 0, 0, 0, 0,
                              nullptr, nullptr, hinst, &state);
  if (!hwnd) {
    UnregisterClassW(kTrayWndClass, hinst);
    return;
  }
  hwnd_.store(hwnd);
  if (stop_requested_.load()) {
    DestroyWindow(hwnd);
    UnregisterClassW(kTrayWndClass, hinst);
    return;
  }
  state.ascii = ascii_.load();
  AddTrayIcon(hwnd, &state);
  if (pending_failure_.load()) NotifyLoadFailure();

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  hwnd_.store(nullptr);
  UnregisterClassW(kTrayWndClass, hinst);
}

}  // namespace suzu::win::server
