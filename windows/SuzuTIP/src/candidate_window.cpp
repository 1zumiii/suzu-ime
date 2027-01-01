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
constexpr UINT_PTR kReplyTimerId = 4;
// 这么久没有任何回复才认定服务端失去响应。进程退出会立即得到通知，不等这个时限。
constexpr UINT kReplyTimeoutMs = 300;
constexpr UINT kMsgReply = WM_APP + 1;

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

void CandidateWindow::SetOwner(HWND owner) {
  if (owner == owner_) return;
  if (hwnd_ != nullptr) Destroy();  // 下次显示时按新的归属重建
  owner_ = owner;
}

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
      kCandidateWndClass, L"", WS_POPUP, 0, 0, 200, 48, owner_, nullptr,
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

void CandidateWindow::ShowVoice(const RECT& anchor) { Present({}, anchor, true, 3); }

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
  if (pending_show_) SetTimer(hwnd_, kPendingTimerId, kPendingTimeoutMs, nullptr);
  if (toast_mode_ && toast != 3) SetTimer(hwnd_, kToastTimerId, kToastTimeoutMs, nullptr);
  if (!Submit(snapshot, options)) {
    // 服务端不在时不要让每次按键都再试一次连接。
    if (retry_after_ <= GetTickCount64()) retry_after_ = GetTickCount64() + 500;
    Disconnect();
    ShowFallback(snapshot, options);
  }
}

bool CandidateWindow::Submit(const protocol::SnapshotResponse& snapshot,
                             const render::Request& options) {
  using transport::TransportStatus;
  if (pipe_.IsConnected() && !pipe_.IsPeerAlive()) Disconnect();
  if (!pipe_.IsConnected()) {
    if (GetTickCount64() < retry_after_) return false;
#ifdef SUZU_RENDER_TEST
    const auto& name = test_pipe_;
#else
    const auto name = transport::BuildDefaultInputPipeName() + render::kSuffix;
#endif
    if (pipe_.Connect(name, 8, 0) != TransportStatus::kOk ||
        pipe_.StartAsyncRecv(hwnd_, kMsgReply) != TransportStatus::kOk) return false;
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
  // 管道缓冲 64 KB，写入即返回；写不进去说明服务端早已不读。
  if (pipe_.SendFrame(render::kDraw, ++request_, payload, 10) != TransportStatus::kOk)
    return false;
  // 已在等待时不重新计时，否则连续打字会让失去响应的服务端永远不被发现。
  if (!awaiting_) SetTimer(hwnd_, kReplyTimerId, kReplyTimeoutMs, nullptr);
  awaiting_ = true;
  display_ = std::move(display);
  options_ = options;
  return true;
}

void CandidateWindow::OnReply() {
  using transport::TransportStatus;
  // 不在等待时也可能收到通知（服务端退出、隐藏前投递的消息）：保留现有画面即可。
  while (awaiting_) {
    protocol::Frame frame;
    const TransportStatus st = pipe_.TryRecvFrame(frame);
    if (st == TransportStatus::kTimeout) return;
    if (st != TransportStatus::kOk || !Accept(frame)) return GiveUp();
  }
}

bool CandidateWindow::Accept(const protocol::Frame& frame) {
  const uint32_t id = frame.header.request_id;
  if (frame.header.message_type != render::kReady ||
      frame.payload.size() != sizeof(render::Reply) ||
      static_cast<int32_t>(id - shown_) <= 0 || static_cast<int32_t>(request_ - id) < 0)
    return false;
  const bool newest = id == request_;
  if (newest) {
    awaiting_ = false;
    KillTimer(hwnd_, kReplyTimerId);
  } else {
    SetTimer(hwnd_, kReplyTimerId, kReplyTimeoutMs, nullptr);
  }
  render::Reply info{};
  memcpy(&info, frame.payload.data(), sizeof(info));
  if (!info.visible) {
    if (newest) Hide();  // 用户关闭了预编辑行，当前没有候选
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
  // 较早的请求画好了也先换上：打字比绘制快时画面仍会前进。服务端已开始画更新的
  // 内容时取不到，等下一条回复。最新的一帧可能恰在拷贝期间被动画翻页，再取一次。
  if (!ReadFrame(id) && (!newest || !ReadFrame(id))) return !newest;
  if (info.poll) SetTimer(hwnd_, kFrameTimer, 15, nullptr);
  else KillTimer(hwnd_, kFrameTimer);
  ShowIfPlaced();
  return true;
}

void CandidateWindow::GiveUp() {
  retry_after_ = GetTickCount64() + 500;
  Disconnect();
  ShowFallback(display_, options_);
}

void CandidateWindow::ShowFallback(const protocol::SnapshotResponse& snapshot,
                                   const render::Request& options) {
  if (!Fallback(snapshot, options)) return Hide();
  content_ = true;
  ShowIfPlaced();
}

void CandidateWindow::ShowIfPlaced() {
  if (pending_show_) return;  // 还不知道光标在哪，等 Reposition
  SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

bool CandidateWindow::ReadFrame(uint32_t request) {
  render::Layout l{};
  if (!render::Copy(*view_, sequence_, request, l, [&](UINT w, UINT h) {
        return EnsureDib(nullptr, w, h) ? bits_ : nullptr;
      }, &reach_)) return false;
  margin_left_ = l.left;
  margin_right_ = l.right;
  margin_top_ = l.top;
  margin_bottom_ = l.bottom;
  width_ = l.width - l.left - l.right;
  height_ = l.height - l.top - l.bottom;
  shown_ = request;
  content_ = true;
  POINT pos = ComputeWindowPos(last_anchor_, width_, height_);
  POINT src{};
  SIZE size{dib_w_, dib_h_};
  // 泛光的预乘颜色大于透明度，系统按相加处理、到 255 封顶（实测），画面不用先处理
  BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
  return UpdateLayeredWindow(hwnd_, nullptr, &pos, &size, dib_dc_, &src,
                             0, &blend, ULW_ALPHA) != FALSE;
}

bool CandidateWindow::Fallback(const protocol::SnapshotResponse& snapshot, render::Request options) {
  std::wstring line;
  if (options.toast) line = options.toast == 3 ? L"千语" : options.toast == 2 ? L"英" : L"中";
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
  reach_ = {};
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
  if (view_ && sequence_ != view_->sequence) ReadFrame(shown_);
}

void CandidateWindow::Disconnect() {
  if (hwnd_) {
    KillTimer(hwnd_, kFrameTimer);
    KillTimer(hwnd_, kReplyTimerId);
  }
  awaiting_ = false;
  shown_ = request_;  // 旧连接上的请求全部作废
  if (view_) UnmapViewOfFile(view_);
  view_ = nullptr;
  sequence_ = 0;
  pipe_.Close();
}

void CandidateWindow::Hide() {
  Disconnect();
  pending_show_ = toast_mode_ = has_last_anchor_ = content_ = false;
  if (hwnd_) {
    KillTimer(hwnd_, kPendingTimerId);
    KillTimer(hwnd_, kToastTimerId);
    ShowWindow(hwnd_, SW_HIDE);
  }
}

void CandidateWindow::Destroy() {
  Disconnect();
  pending_show_ = toast_mode_ = has_last_anchor_ = content_ = false;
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
  POINT at{anchor_rect.left, anchor_rect.bottom + 4 + reach_.top};
  HMONITOR mon = MonitorFromRect(&anchor_rect, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (GetMonitorInfoW(mon, &mi)) at = PlacePanel(anchor_rect, mi.rcWork, width, height, reach_);
  return POINT{at.x - margin_left_, at.y - margin_top_};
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
  if (!content_) {
    if (!awaiting_) return;
    // 第一帧还在画：记下位置，画好直接显示在这里。
    last_anchor_ = anchor_rect;
    has_last_anchor_ = true;
    pending_show_ = false;
    KillTimer(hwnd_, kPendingTimerId);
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
  if (self && msg == kMsgReply) {
    self->OnReply();
    return 0;
  }
  if (self && msg == WM_TIMER && wparam == kReplyTimerId) {
    KillTimer(hwnd, kReplyTimerId);
    self->OnReply();  // 线程自己卡住过时，回复可能已经到了
    if (self->awaiting_) self->GiveUp();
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
      self->content_ = false;
    }
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace suzu::win::tip
