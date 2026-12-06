#include "candidate_window.h"

#include <algorithm>
#include <mutex>
#include <string>

#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::tip {

namespace {

constexpr wchar_t kCandidateWndClass[] = L"SuzuWinCandidateWindow";
constexpr int kPaddingX = 12;
constexpr int kPaddingY = 9;
constexpr int kItemGap = 14;

bool IsSystemDarkMode() noexcept {
  HKEY key = nullptr;
  if (RegOpenKeyExW(
          HKEY_CURRENT_USER,
          L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
          0, KEY_READ, &key) != ERROR_SUCCESS) {
    return false;
  }
  DWORD val = 1;
  DWORD sz = sizeof(val);
  DWORD type = 0;
  const LONG rc = RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type,
                                   reinterpret_cast<LPBYTE>(&val), &sz);
  RegCloseKey(key);
  return rc == ERROR_SUCCESS && type == REG_DWORD && val == 0;
}

std::wstring BuildAiBadgeText(int32_t ai_state) {
  switch (ai_state) {
    case 3:  // SUZU_AI_READY
      return L"\u2726 AI";
    case 2:  // SUZU_AI_LOADING
      return L"AI\u2026";
    case 4:  // SUZU_AI_TRIPPED
      return L"AI \u6682\u505C";
    default:
      return L"";
  }
}

std::mutex g_wnd_class_mu;
HINSTANCE g_module_instance = nullptr;
ATOM g_wnd_class_atom = 0;

HINSTANCE ResolveModuleInstance() noexcept {
  return g_module_instance != nullptr ? g_module_instance
                                      : GetModuleHandleW(nullptr);
}

bool EnsureWindowClassRegistered() {
  std::lock_guard<std::mutex> lock(g_wnd_class_mu);
  if (g_wnd_class_atom != 0) {
    return true;
  }
  HINSTANCE hinst = ResolveModuleInstance();
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
  wc.lpfnWndProc = &CandidateWindow::WndProc;
  wc.hInstance = hinst;
  wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
  wc.lpszClassName = kCandidateWndClass;
  ATOM atom = RegisterClassExW(&wc);
  if (atom == 0 && GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
    // Re-register cleanly in case a stale class remained on this HINSTANCE.
    UnregisterClassW(kCandidateWndClass, hinst);
    atom = RegisterClassExW(&wc);
  }
  g_wnd_class_atom = atom;
  return g_wnd_class_atom != 0;
}

}  // namespace

void CandidateWindow::SetModuleInstance(HINSTANCE instance) noexcept {
  std::lock_guard<std::mutex> lock(g_wnd_class_mu);
  g_module_instance = instance;
}

void CandidateWindow::UnregisterWindowClass() noexcept {
  std::lock_guard<std::mutex> lock(g_wnd_class_mu);
  if (g_wnd_class_atom != 0) {
    UnregisterClassW(kCandidateWndClass, ResolveModuleInstance());
    g_wnd_class_atom = 0;
  }
}

CandidateWindow::~CandidateWindow() { Destroy(); }

bool CandidateWindow::EnsureCreated() {
  if (hwnd_ != nullptr) {
    return true;
  }
  if (!EnsureWindowClassRegistered()) {
    return false;
  }
  hwnd_ = CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
      kCandidateWndClass, L"", WS_POPUP, 0, 0, 200, 48, nullptr, nullptr,
      ResolveModuleInstance(), this);
  if (hwnd_ == nullptr) {
    return false;
  }
  font_ = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
                      L"Microsoft YaHei UI");
  return true;
}

void CandidateWindow::Update(const protocol::SnapshotResponse& snapshot,
                             const RECT& anchor_rect) {
  if (snapshot.candidates.empty() && snapshot.preedit.empty()) {
    Hide();
    return;
  }
  if (!EnsureCreated()) {
    return;
  }
  snapshot_ = snapshot;

  // Measure horizontal candidate bar size.
  HDC hdc = GetDC(hwnd_);
  HGDIOBJ old_font = font_ ? SelectObject(hdc, font_) : nullptr;

  int width = kPaddingX * 2;
  int line_height = 24;
  SIZE sz{};
  std::wstring preedit_w;
  transport::Utf8ToWide(snapshot_.preedit, preedit_w);
  if (!preedit_w.empty() &&
      GetTextExtentPoint32W(hdc, preedit_w.c_str(),
                            static_cast<int>(preedit_w.size()), &sz)) {
    int pre_w = static_cast<int>(sz.cx) + kPaddingX * 2;
    const std::wstring badge = BuildAiBadgeText(snapshot_.ai_state);
    if (!badge.empty()) {
      SIZE bsz{};
      if (GetTextExtentPoint32W(hdc, badge.c_str(),
                                static_cast<int>(badge.size()), &bsz)) {
        pre_w += static_cast<int>(bsz.cx) + 18;
      }
    }
    width = std::max(width, pre_w);
    line_height = std::max(line_height, static_cast<int>(sz.cy) + 4);
  }

  int cand_row_w = kPaddingX * 2;
  for (size_t i = 0; i < snapshot_.candidates.size(); ++i) {
    const auto& c = snapshot_.candidates[i];
    std::wstring label_w;
    if (!c.label.empty()) {
      transport::Utf8ToWide(c.label, label_w);
    } else {
      label_w = std::to_wstring(i + 1);
    }
    std::wstring text_w;
    transport::Utf8ToWide(c.text, text_w);
    std::wstring item = label_w + L". " + text_w;
    if (!c.comment.empty()) {
      std::wstring comment_w;
      transport::Utf8ToWide(c.comment, comment_w);
      item += L" " + comment_w;
    }
    if (GetTextExtentPoint32W(hdc, item.c_str(), static_cast<int>(item.size()),
                              &sz)) {
      cand_row_w += static_cast<int>(sz.cx) + kItemGap;
      line_height = std::max(line_height, static_cast<int>(sz.cy) + 4);
    }
  }
  width = std::max(width, cand_row_w);
  width = std::clamp(width, 140, 960);

  const int rows = (!preedit_w.empty() ? 1 : 0) +
                   (!snapshot_.candidates.empty() ? 1 : 0);
  const int height = kPaddingY * 2 + rows * line_height + (rows > 1 ? 4 : 0);

  if (old_font) SelectObject(hdc, old_font);
  ReleaseDC(hwnd_, hdc);

  // Position below caret and clamp to monitor work area.
  int x = anchor_rect.left;
  int y = anchor_rect.bottom + 4;
  HMONITOR mon = MonitorFromRect(&anchor_rect, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (GetMonitorInfoW(mon, &mi)) {
    const RECT& wa = mi.rcWork;
    if (x + width > wa.right) x = wa.right - width;
    if (x < wa.left) x = wa.left;
    if (y + height > wa.bottom) y = anchor_rect.top - height - 4;
    if (y < wa.top) y = wa.top;
  }

  SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width, height,
               SWP_NOACTIVATE | SWP_SHOWWINDOW);
  InvalidateRect(hwnd_, nullptr, TRUE);
}

void CandidateWindow::Reposition(const RECT& anchor_rect) {
  if (hwnd_ == nullptr || !IsWindowVisible(hwnd_)) {
    return;
  }
  RECT cur{};
  if (!GetWindowRect(hwnd_, &cur)) {
    return;
  }
  const int width = cur.right - cur.left;
  const int height = cur.bottom - cur.top;
  int x = anchor_rect.left;
  int y = anchor_rect.bottom + 4;
  HMONITOR mon = MonitorFromRect(&anchor_rect, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (GetMonitorInfoW(mon, &mi)) {
    const RECT& wa = mi.rcWork;
    if (x + width > wa.right) x = wa.right - width;
    if (x < wa.left) x = wa.left;
    if (y + height > wa.bottom) y = anchor_rect.top - height - 4;
    if (y < wa.top) y = wa.top;
  }
  SetWindowPos(hwnd_, HWND_TOPMOST, x, y, 0, 0,
               SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOZORDER);
}

void CandidateWindow::Hide() {
  if (hwnd_ != nullptr) {
    ShowWindow(hwnd_, SW_HIDE);
  }
}

void CandidateWindow::Destroy() {
  if (hwnd_ != nullptr) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  if (font_ != nullptr) {
    DeleteObject(font_);
    font_ = nullptr;
  }
}

void CandidateWindow::Paint(HDC hdc) {
  RECT rc{};
  GetClientRect(hwnd_, &rc);

  const bool dark = IsSystemDarkMode();
  const COLORREF bg_col = dark ? RGB(30, 31, 36) : RGB(252, 252, 253);
  const COLORREF border_col = dark ? RGB(66, 70, 82) : RGB(210, 214, 220);
  const COLORREF preedit_col = dark ? RGB(165, 180, 252) : RGB(55, 65, 81);
  const COLORREF hl_bg_col = dark ? RGB(59, 76, 118) : RGB(224, 238, 255);
  const COLORREF hl_fg_col = dark ? RGB(248, 250, 252) : RGB(15, 76, 156);
  const COLORREF text_col = dark ? RGB(226, 232, 240) : RGB(31, 41, 55);
  const COLORREF comment_col = dark ? RGB(148, 163, 184) : RGB(107, 114, 128);
  const COLORREF badge_col = dark ? RGB(192, 132, 252) : RGB(109, 40, 217);

  HBRUSH bg = CreateSolidBrush(bg_col);
  FillRect(hdc, &rc, bg);
  DeleteObject(bg);

  HPEN border = CreatePen(PS_SOLID, 1, border_col);
  HGDIOBJ old_pen = SelectObject(hdc, border);
  HGDIOBJ old_brush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
  Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);
  SelectObject(hdc, old_brush);
  SelectObject(hdc, old_pen);
  DeleteObject(border);

  HGDIOBJ old_font = font_ ? SelectObject(hdc, font_) : nullptr;
  SetBkMode(hdc, TRANSPARENT);

  int y = kPaddingY;
  std::wstring preedit_w;
  transport::Utf8ToWide(snapshot_.preedit, preedit_w);
  if (!preedit_w.empty()) {
    SetTextColor(hdc, preedit_col);
    TextOutW(hdc, kPaddingX, y, preedit_w.c_str(),
             static_cast<int>(preedit_w.size()));
    SIZE sz{};
    GetTextExtentPoint32W(hdc, preedit_w.c_str(),
                          static_cast<int>(preedit_w.size()), &sz);

    const std::wstring badge = BuildAiBadgeText(snapshot_.ai_state);
    if (!badge.empty()) {
      SIZE bsz{};
      if (GetTextExtentPoint32W(hdc, badge.c_str(),
                                static_cast<int>(badge.size()), &bsz)) {
        SetTextColor(hdc, badge_col);
        const int bx = std::max(kPaddingX + static_cast<int>(sz.cx) + 12,
                                static_cast<int>(rc.right) - kPaddingX -
                                    static_cast<int>(bsz.cx));
        TextOutW(hdc, bx, y, badge.c_str(), static_cast<int>(badge.size()));
      }
    }
    y += static_cast<int>(sz.cy) + 6;
  }

  int x = kPaddingX;
  for (size_t i = 0; i < snapshot_.candidates.size(); ++i) {
    const auto& c = snapshot_.candidates[i];
    std::wstring label_w;
    if (!c.label.empty()) {
      transport::Utf8ToWide(c.label, label_w);
    } else {
      label_w = std::to_wstring(i + 1);
    }
    std::wstring text_w;
    transport::Utf8ToWide(c.text, text_w);
    std::wstring main_item = label_w + L". " + text_w;
    std::wstring comment_w;
    if (!c.comment.empty()) {
      transport::Utf8ToWide(c.comment, comment_w);
    }

    SIZE main_sz{};
    GetTextExtentPoint32W(hdc, main_item.c_str(),
                          static_cast<int>(main_item.size()), &main_sz);
    SIZE comm_sz{};
    if (!comment_w.empty()) {
      GetTextExtentPoint32W(hdc, comment_w.c_str(),
                            static_cast<int>(comment_w.size()), &comm_sz);
    }
    const int total_w =
        static_cast<int>(main_sz.cx) +
        (comment_w.empty() ? 0 : (4 + static_cast<int>(comm_sz.cx)));

    const bool selected = (static_cast<int32_t>(i) == snapshot_.highlighted);
    if (selected) {
      RECT hl{x - 4, y - 2, x + total_w + 4, y + main_sz.cy + 2};
      HBRUSH hl_brush = CreateSolidBrush(hl_bg_col);
      FillRect(hdc, &hl, hl_brush);
      DeleteObject(hl_brush);
      SetTextColor(hdc, hl_fg_col);
    } else {
      SetTextColor(hdc, text_col);
    }
    TextOutW(hdc, x, y, main_item.c_str(), static_cast<int>(main_item.size()));
    if (!comment_w.empty()) {
      SetTextColor(hdc, selected ? hl_fg_col : comment_col);
      TextOutW(hdc, x + static_cast<int>(main_sz.cx) + 4, y, comment_w.c_str(),
               static_cast<int>(comment_w.size()));
    }
    x += total_w + kItemGap;
  }

  if (old_font) SelectObject(hdc, old_font);
}

LRESULT CALLBACK CandidateWindow::WndProc(HWND hwnd,
                                          UINT msg,
                                          WPARAM wparam,
                                          LPARAM lparam) {
  auto* self =
      reinterpret_cast<CandidateWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
    self = static_cast<CandidateWindow*>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    return TRUE;
  }
  if (msg == WM_PAINT && self != nullptr) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    self->Paint(hdc);
    EndPaint(hwnd, &ps);
    return 0;
  }
  if (msg == WM_MOUSEACTIVATE) {
    return MA_NOACTIVATE;
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace suzu::win::tip
