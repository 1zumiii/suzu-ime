#include "candidate_window.h"
#include "candidate_anchor.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>

#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::tip {

namespace {

constexpr wchar_t kCandidateWndClass[] = L"SuzuWinCandidateWindow";
constexpr UINT_PTR kFrameTimer = 3;
constexpr UINT_PTR kPendingTimerId = 1;
constexpr UINT kPendingTimeoutMs = 150;
constexpr UINT_PTR kToastTimerId = 2;
constexpr UINT kToastTimeoutMs = 850;

std::mutex g_wnd_class_mu;
// DllMain 在加载器锁下写入，不能加锁，所以用原子量。
std::atomic<HINSTANCE> g_module_instance{nullptr};
ATOM g_wnd_class_atom = 0;

HINSTANCE ResolveModuleInstance() noexcept {
  HINSTANCE h = g_module_instance.load();
  return h != nullptr ? h : GetModuleHandleW(nullptr);
}

bool EnsureWindowClassRegistered() {
  std::lock_guard<std::mutex> lock(g_wnd_class_mu);
  if (g_wnd_class_atom != 0) {
    return true;
  }
  HINSTANCE hinst = ResolveModuleInstance();
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  // 不用 CS_DROPSHADOW：系统阴影是方的，圆角面板的阴影由 Render 自己画。
  wc.style = 0;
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
  g_module_instance.store(instance);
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
      // 分层窗口用 UpdateLayeredWindow 整块送出，带每像素透明度。
      // 候选窗不处理鼠标点击，直接加 WS_EX_TRANSPARENT 让整窗跨进程点击穿透（W5）。
      WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT,
      kCandidateWndClass, L"", WS_POPUP, 0, 0, 200, 48, nullptr, nullptr,
      ResolveModuleInstance(), this);
  return hwnd_ != nullptr;
}

void CandidateWindow::Update(const protocol::SnapshotResponse& snapshot,
                             const RECT& anchor, bool has_anchor) {
  if (snapshot.preedit.empty() && snapshot.candidates.empty()) return Hide();
  Present(snapshot, anchor, has_anchor, 0);
}

void CandidateWindow::ShowModeToast(bool ascii, const RECT& anchor, bool has_anchor) {
  Present({}, has_anchor ? anchor : ResolveFallbackToastAnchor(), true, ascii ? 2 : 1);
}

void CandidateWindow::Present(const protocol::SnapshotResponse& snapshot, RECT anchor,
                              bool has_anchor, UINT toast) {
  if (!EnsureCreated()) return;
  KillTimer(hwnd_, kPendingTimerId);
  KillTimer(hwnd_, kToastTimerId);
  toast_mode_ = toast != 0;
  if (has_anchor) {
    last_anchor_ = anchor;
    has_last_anchor_ = true;
  } else if (has_last_anchor_) {
    anchor = last_anchor_;
  }
  pending_show_ = !has_last_anchor_;
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  GetMonitorInfoW(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST), &mi);
  render::Request options{DpiForAnchor(anchor), toast, UINT(mi.rcWork.right - mi.rcWork.left)};
  KillTimer(hwnd_, kFrameTimer);
  if (!Request(snapshot, options)) {
    // 服务端无响应时不要让每次按键都再等一次超时。
    if (retry_after_ <= GetTickCount64()) retry_after_ = GetTickCount64() + 500;
    Disconnect();
    if (!Fallback(snapshot, options)) return Hide();
  } else if (!width_) {
    return Hide();  // 用户关闭了预编辑行，当前没有候选
  } else if (poll_) {
    SetTimer(hwnd_, kFrameTimer, 16, nullptr);
  }
  if (pending_show_) {
    SetTimer(hwnd_, kPendingTimerId, kPendingTimeoutMs, nullptr);
  } else {
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  }
  if (toast_mode_) SetTimer(hwnd_, kToastTimerId, kToastTimeoutMs, nullptr);
}

bool CandidateWindow::Request(const protocol::SnapshotResponse& snapshot, render::Request options) {
  using transport::TransportStatus;
  if (view_ && !pipe_.IsPeerAlive()) Disconnect();
  if (!pipe_.IsConnected()) {
    if (GetTickCount64() < retry_after_) return false;
#ifdef SUZU_RENDER_TEST
    const auto& name = test_pipe_;
#else
    const auto name = transport::BuildDefaultInputPipeName() + render::kSuffix;
#endif
    if (pipe_.Connect(name, 8, 0) != TransportStatus::kOk) return false;
  }
  protocol::SnapshotResponse display;
  display.candidates = snapshot.candidates;
  display.preedit = snapshot.preedit;
  display.highlighted = snapshot.highlighted;
  display.ai_state = snapshot.ai_state;
  display.page_no = snapshot.page_no;
  display.is_last_page = snapshot.is_last_page;
  std::vector<uint8_t> payload;
  if (protocol::EncodeSnapshotResponse(display, payload) != protocol::ErrorCode::kOk)
    return false;
  const auto* bytes = reinterpret_cast<const uint8_t*>(&options);
  payload.insert(payload.end(), bytes, bytes + sizeof(options));
  protocol::Frame response;
  ++request_;
  if (pipe_.SendFrame(render::kDraw, request_, payload, 10) != TransportStatus::kOk ||
      pipe_.RecvFrame(response, view_ ? 20 : 50) != TransportStatus::kOk ||
      response.header.message_type != render::kReady ||
      response.header.request_id != request_ || response.payload.size() != sizeof(render::Reply))
    return false;
  render::Reply info{};
  memcpy(&info, response.payload.data(), sizeof(info));
  poll_ = info.poll != 0;
  if (!info.visible) {
    width_ = 0;
    return true;
  }
  if (!view_) {
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, render::Name(info.mapping).c_str());
    if (!h) return false;
    view_ = static_cast<const render::Surface*>(
        MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(render::Surface)));
    CloseHandle(h);
    if (!view_) return false;
  }
  // 动画可能恰在拷贝期间翻页，最多再取一次。
  if (ReadFrame()) return true;
  return ReadFrame();
}

bool CandidateWindow::ReadFrame() {
  render::Layout l{};
  if (!render::Copy(*view_, sequence_, request_, l, [&](UINT w, UINT h) {
        return EnsureDib(nullptr, w, h) ? bits_ : nullptr;
      })) return false;
  margin_left_ = l.left;
  margin_right_ = l.right;
  margin_top_ = l.top;
  margin_bottom_ = l.bottom;
  width_ = l.width - l.left - l.right;
  height_ = l.height - l.top - l.bottom;
  POINT pos = ComputeWindowPos(last_anchor_, width_, height_);
  POINT src{};
  SIZE size{dib_w_, dib_h_};
  BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
  return UpdateLayeredWindow(hwnd_, nullptr, &pos, &size, dib_dc_, &src,
                             0, &blend, ULW_ALPHA) != FALSE;
}

bool CandidateWindow::Fallback(const protocol::SnapshotResponse& snapshot, render::Request options) {
  std::wstring line;
  if (options.toast) line = options.toast == 2 ? L"英" : L"中";
  else transport::Utf8ToWide(snapshot.preedit, line);
  for (size_t i = 0; i < snapshot.candidates.size(); ++i) {
    std::wstring text, label;
    const auto& c = snapshot.candidates[i];
    transport::Utf8ToWide(c.text, text);
    transport::Utf8ToWide(c.label, label);
    line += static_cast<int>(i) == snapshot.highlighted ? L"  ▶" : L"  ";
    line += (label.empty() ? std::to_wstring(i + 1) : label) + L"." + text;
  }
  margin_left_ = margin_top_ = margin_right_ = margin_bottom_ = 0;
  const int em = MulDiv(17, options.dpi, 96);
  HFONT font = CreateFontW(-em, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, 0, 0, 0, 0, L"Microsoft YaHei UI");
  HDC dc = CreateCompatibleDC(nullptr);
  if (!font || !dc) {
    if (dc) DeleteDC(dc);
    if (font) DeleteObject(font);
    return false;
  }
  auto old = SelectObject(dc, font);
  RECT rc{0, 0, LONG(options.work_width ? options.work_width * 9 / 10 : 960), 0};
  constexpr UINT flags = DT_NOPREFIX | DT_WORDBREAK | DT_EDITCONTROL;
  DrawTextW(dc, line.c_str(), -1, &rc, flags | DT_CALCRECT);
  SelectObject(dc, old);
  DeleteDC(dc);
  width_ = std::clamp<int>(rc.right + em, em * 2, 4096);
  height_ = std::clamp<int>(rc.bottom + em, em * 2, 1024);
  if (!EnsureDib(nullptr, width_, height_)) {
    DeleteObject(font);
    return false;
  }
  old = SelectObject(dib_dc_, font);
  RECT area{0, 0, width_, height_};
  FillRect(dib_dc_, &area, GetSysColorBrush(COLOR_WINDOW));
  SetTextColor(dib_dc_, GetSysColor(COLOR_WINDOWTEXT));
  SetBkMode(dib_dc_, TRANSPARENT);
  InflateRect(&area, -em / 2, -em / 2);
  DrawTextW(dib_dc_, line.c_str(), -1, &area, flags);
  SelectObject(dib_dc_, old);
  DeleteObject(font);
  POINT pos = ComputeWindowPos(last_anchor_, width_, height_), src{};
  SIZE size{width_, height_};
  return UpdateLayeredWindow(hwnd_, nullptr, &pos, &size, dib_dc_, &src, 0, nullptr,
                             ULW_OPAQUE) != FALSE;
}

void CandidateWindow::Poll() {
  if (view_ && sequence_ != view_->sequence) ReadFrame();
}

void CandidateWindow::Disconnect() {
  if (hwnd_) KillTimer(hwnd_, kFrameTimer);
  if (view_) UnmapViewOfFile(view_);
  view_ = nullptr;
  sequence_ = 0;
  pipe_.Close();
}

void CandidateWindow::Hide() {
  Disconnect();
  pending_show_ = toast_mode_ = has_last_anchor_ = false;
  if (hwnd_) {
    KillTimer(hwnd_, kPendingTimerId);
    KillTimer(hwnd_, kToastTimerId);
    ShowWindow(hwnd_, SW_HIDE);
  }
}

void CandidateWindow::Destroy() {
  Disconnect();
  pending_show_ = toast_mode_ = has_last_anchor_ = false;
  if (hwnd_) {
    HWND h = hwnd_;
    hwnd_ = nullptr;
    SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    if (GetWindowThreadProcessId(h, nullptr) == GetCurrentThreadId()) DestroyWindow(h);
    else PostMessageW(h, WM_CLOSE, 0, 0);
  }
  ReleaseDib();
}


POINT CandidateWindow::ComputeWindowPos(const RECT& anchor_rect,
                                        int width,
                                        int height) const {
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
  return POINT{x - margin_left_, y - margin_top_};
}

void CandidateWindow::PlaceAt(const RECT& anchor_rect,
                              int width,
                              int height,
                              bool show) {
  const POINT pos = ComputeWindowPos(anchor_rect, width, height);
  // 窗口比面板大（阴影、装饰、挂件），按面板位置摆放。
  SetWindowPos(hwnd_, HWND_TOPMOST, pos.x, pos.y,
               width + margin_left_ + margin_right_, height + margin_top_ + margin_bottom_,
               SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : 0));
}

void CandidateWindow::Reposition(const RECT& anchor_rect) {
  if (hwnd_ == nullptr) {
    return;
  }
  const bool visible = IsWindowVisible(hwnd_) != FALSE;
  if (!visible && !pending_show_) {
    return;
  }
  if (visible && !pending_show_ && has_last_anchor_ && EqualRect(&last_anchor_, &anchor_rect))
    return;
  // A pending window was measured without knowing the monitor; if the
  // anchor's DPI differs, the next Update re-measures. Showing now beats
  // waiting for another key.
  last_anchor_ = anchor_rect;
  has_last_anchor_ = true;
  if (pending_show_) KillTimer(hwnd_, kPendingTimerId);
  PlaceAt(anchor_rect, width_, height_, true);
  pending_show_ = false;
}

bool CandidateWindow::EnsureDib(HDC screen, int full_w, int full_h) {
  if (dib_dc_ != nullptr && dib_bmp_ != nullptr && dib_w_ == full_w && dib_h_ == full_h) {
    return true;
  }
  ReleaseDib();
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = full_w;
  bi.bmiHeader.biHeight = -full_h;  // 自上而下
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  HDC mem = CreateCompatibleDC(screen);
  void* bits = nullptr;
  HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (mem == nullptr || bmp == nullptr) {
    if (bmp != nullptr) DeleteObject(bmp);
    if (mem != nullptr) DeleteDC(mem);
    return false;
  }
  bits_ = bits;
  dib_dc_ = mem;
  dib_bmp_ = bmp;
  dib_old_bmp_ = SelectObject(dib_dc_, dib_bmp_);
  dib_w_ = full_w;
  dib_h_ = full_h;
  return true;
}

void CandidateWindow::ReleaseDib() noexcept {
  if (dib_dc_ != nullptr) {
    if (dib_old_bmp_ != nullptr) {
      SelectObject(dib_dc_, dib_old_bmp_);
      dib_old_bmp_ = nullptr;
    }
    DeleteDC(dib_dc_);
    dib_dc_ = nullptr;
  }
  if (dib_bmp_ != nullptr) {
    DeleteObject(dib_bmp_);
    dib_bmp_ = nullptr;
  }
  dib_w_ = 0;
  dib_h_ = 0;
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
  if (msg == WM_ERASEBKGND) {
    return 1;
  }
  if (msg == WM_PAINT) {
    PAINTSTRUCT ps{};
    BeginPaint(hwnd, &ps);
    EndPaint(hwnd, &ps);
    return 0;
  }
  if (msg == WM_TIMER && wparam == kPendingTimerId) {
    KillTimer(hwnd, kPendingTimerId);
    if (self != nullptr && self->pending_show_) {
      GUITHREADINFO gti{};
      gti.cbSize = sizeof(gti);
      RECT focus{};
      if (GetGUIThreadInfo(GetCurrentThreadId(), &gti) &&
          gti.hwndFocus != nullptr && GetWindowRect(gti.hwndFocus, &focus)) {
        const LONG mid = focus.top + (focus.bottom - focus.top) / 2;
        self->Reposition(RECT{focus.left + 16, mid, focus.left + 16, mid});
      }
    }
    return 0;
  }
  if (msg == WM_TIMER && wparam == kToastTimerId) {
    KillTimer(hwnd, kToastTimerId);
    if (self != nullptr && self->toast_mode_) {
      self->Hide();
    }
    return 0;
  }
  if (self && msg == WM_TIMER && wparam == kFrameTimer) {
    self->Poll();
    return 0;
  }
  if (msg == WM_MOUSEACTIVATE) {
    return MA_NOACTIVATE;
  }
  if (msg == WM_DPICHANGED) {
    // 尺寸按锚点所在显示器的 DPI 自己算好了；交给默认处理会按建议矩形再缩放一次，
    // 第一次弹到另一块 DPI 不同的屏幕上时大小就错了。
    return 0;
  }
  if (msg == WM_NCDESTROY) {
    // 窗口被宿主或系统销毁（不是我们自己 Destroy）时，清掉句柄和绑定的绘制目标，
    // 下次显示会重新创建窗口；否则候选窗从此再也不出现。
    if (self != nullptr) {
      self->hwnd_ = nullptr;
      self->Disconnect();
      self->pending_show_ = false;
      self->toast_mode_ = false;
    }
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace suzu::win::tip
