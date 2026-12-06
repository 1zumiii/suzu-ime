#include "tray_icon.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <cstring>

namespace suzu::win::server {

namespace {

constexpr wchar_t kTrayWndClass[] = L"SuzuServerTrayHostWindow";
constexpr UINT kWmTrayIcon = WM_APP + 101;
constexpr UINT kTrayIconId = 1;

constexpr UINT kCmdOpenSettings = 1001;
constexpr UINT kCmdDeploy = 1002;
constexpr UINT kCmdSync = 1003;
constexpr UINT kCmdOpenUserDir = 1004;
constexpr UINT kCmdExit = 1005;

struct TrayState {
  TrayCallbacks* callbacks = nullptr;
  NOTIFYICONDATAW nid{};
  HICON custom_icon = nullptr;
  bool icon_added = false;
  UINT taskbar_created_msg = 0;
};

// Create a crisp 32x32 indigo rounded-square icon with a white "铃" glyph so
// the Suzu tray icon is immediately recognizable on Windows 11.
HICON CreateSuzuTrayIcon() noexcept {
  constexpr int kSize = 32;
  HDC screen = GetDC(nullptr);
  if (!screen) return nullptr;
  HDC mem = CreateCompatibleDC(screen);
  if (!mem) {
    ReleaseDC(nullptr, screen);
    return nullptr;
  }

  BITMAPV5HEADER bi{};
  bi.bV5Size = sizeof(bi);
  bi.bV5Width = kSize;
  bi.bV5Height = -kSize;
  bi.bV5Planes = 1;
  bi.bV5BitCount = 32;
  bi.bV5Compression = BI_BITFIELDS;
  bi.bV5RedMask = 0x00FF0000;
  bi.bV5GreenMask = 0x0000FF00;
  bi.bV5BlueMask = 0x000000FF;
  bi.bV5AlphaMask = 0xFF000000;

  void* bits = nullptr;
  HBITMAP color_bmp = CreateDIBSection(
      screen, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits,
      nullptr, 0);
  HBITMAP mask_bmp = CreateBitmap(kSize, kSize, 1, 1, nullptr);
  if (!color_bmp || !mask_bmp || !bits) {
    if (color_bmp) DeleteObject(color_bmp);
    if (mask_bmp) DeleteObject(mask_bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return nullptr;
  }

  HGDIOBJ old_bmp = SelectObject(mem, color_bmp);
  // Fill solid indigo background (#4F46E5) and draw crisp white "铃".
  HBRUSH bg = CreateSolidBrush(RGB(79, 70, 229));
  HPEN pen = CreatePen(PS_SOLID, 1, RGB(129, 140, 248));
  HGDIOBJ old_br = SelectObject(mem, bg);
  HGDIOBJ old_pen = SelectObject(mem, pen);
  RoundRect(mem, 1, 1, kSize - 1, kSize - 1, 8, 8);
  SelectObject(mem, old_br);
  SelectObject(mem, old_pen);
  DeleteObject(bg);
  DeleteObject(pen);

  HFONT font = CreateFontW(
      20, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
      DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
  HGDIOBJ old_font = font ? SelectObject(mem, font) : nullptr;
  SetBkMode(mem, TRANSPARENT);
  SetTextColor(mem, RGB(255, 255, 255));
  RECT rc{0, 0, kSize, kSize};
  DrawTextW(mem, L"铃", 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  if (old_font) SelectObject(mem, old_font);
  if (font) DeleteObject(font);

  // Set opaque alpha on drawn pixels inside the rounded square.
  auto* px = static_cast<uint32_t*>(bits);
  for (int i = 0; i < kSize * kSize; ++i) {
    if ((px[i] & 0x00FFFFFFu) != 0) {
      px[i] |= 0xFF000000u;
    }
  }

  SelectObject(mem, old_bmp);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);

  ICONINFO ii{};
  ii.fIcon = TRUE;
  ii.hbmMask = mask_bmp;
  ii.hbmColor = color_bmp;
  HICON icon = CreateIconIndirect(&ii);
  DeleteObject(color_bmp);
  DeleteObject(mask_bmp);
  return icon;
}

void AddTrayIcon(HWND hwnd, TrayState* st) {
  if (!st) return;
  if (!st->custom_icon) {
    st->custom_icon = CreateSuzuTrayIcon();
  }
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = hwnd;
  nid.uID = kTrayIconId;
  nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  nid.uCallbackMessage = kWmTrayIcon;
  nid.hIcon = st->custom_icon
                  ? st->custom_icon
                  : LoadIconW(nullptr, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
  wcsncpy_s(nid.szTip, L"Suzu 输入法（点击打开设置）", _TRUNCATE);
  if (Shell_NotifyIconW(NIM_ADD, &nid)) {
    st->nid = nid;
    st->icon_added = true;
  }
}

void ShowContextMenu(HWND hwnd) {
  HMENU menu = CreatePopupMenu();
  if (!menu) return;
  AppendMenuW(menu, MF_STRING, kCmdOpenSettings, L"打开 Suzu 设置…");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kCmdDeploy, L"重新部署配置");
  AppendMenuW(menu, MF_STRING, kCmdSync, L"同步用户词库");
  AppendMenuW(menu, MF_STRING, kCmdOpenUserDir, L"打开用户数据目录");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kCmdExit, L"退出 Suzu 服务");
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

  switch (msg) {
    case kWmTrayIcon: {
      const UINT ev = LOWORD(lparam);
      if (ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK) {
        if (st && st->callbacks && st->callbacks->on_open_settings) {
          st->callbacks->on_open_settings();
        }
      } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
        ShowContextMenu(hwnd);
      }
      return 0;
    }
    case WM_COMMAND: {
      if (!st || !st->callbacks) return 0;
      switch (LOWORD(wparam)) {
        case kCmdOpenSettings:
          if (st->callbacks->on_open_settings) st->callbacks->on_open_settings();
          break;
        case kCmdDeploy:
          if (st->callbacks->on_deploy) st->callbacks->on_deploy();
          break;
        case kCmdSync:
          if (st->callbacks->on_sync) st->callbacks->on_sync();
          break;
        case kCmdOpenUserDir:
          if (st->callbacks->on_open_user_dir) st->callbacks->on_open_user_dir();
          break;
        case kCmdExit:
          if (st->callbacks->on_exit) st->callbacks->on_exit();
          break;
      }
      return 0;
    }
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
  if (hwnd_ != nullptr) {
    PostMessageW(static_cast<HWND>(hwnd_), WM_CLOSE, 0, 0);
  }
  if (thread_.joinable()) {
    thread_.join();
  }
  hwnd_ = nullptr;
  started_ = false;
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
  hwnd_ = hwnd;
  AddTrayIcon(hwnd, &state);

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  hwnd_ = nullptr;
  UnregisterClassW(kTrayWndClass, hinst);
}

}  // namespace suzu::win::server
