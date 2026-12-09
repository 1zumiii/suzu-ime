#include "candidate_window.h"

#include <d2d1.h>
#include <dwrite.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string>

#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::tip {

namespace {

constexpr wchar_t kCandidateWndClass[] = L"SuzuWinCandidateWindow";
constexpr wchar_t kFontFamily[] = L"Microsoft YaHei UI";
// Sizes in pixels at 96 DPI; scaled by the anchor monitor's DPI.
constexpr float kFontSize = 16.0f;
constexpr float kPaddingX = 12.0f;
constexpr float kPaddingY = 9.0f;
constexpr float kItemGap = 14.0f;
constexpr float kVertItemGap = 5.0f;
constexpr float kCommentGap = 4.0f;
// 注释字号相对候选字的比例。Mac 候选字 17pt、注释 12pt（约 0.7）。
constexpr float kCommentScale = 0.75f;
constexpr float kRowGap = 6.0f;
constexpr float kBadgeGap = 12.0f;
// AI 标记正方形的边长，按字号的比例。Android 把标记放大到注释字号的 1.25 倍。
constexpr float kMarkerSide = 0.74f;
constexpr float kMinLineHeight = 24.0f;
constexpr float kMinWidth = 140.0f;
constexpr float kMaxWidth = 960.0f;
constexpr UINT_PTR kPendingTimerId = 1;
constexpr UINT kPendingTimeoutMs = 150;
constexpr UINT_PTR kToastTimerId = 2;
constexpr UINT kToastTimeoutMs = 850;
constexpr ULONGLONG kAppearanceCheckIntervalMs = 250;

std::wstring GetAppearanceFilePath() {
  wchar_t buf[MAX_PATH * 4]{};
  const DWORD n = GetEnvironmentVariableW(
      L"LOCALAPPDATA", buf, static_cast<DWORD>(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) {
    return {};
  }
  return std::wstring(buf, n) + L"\\Suzu\\rime\\suzu_appearance.json";
}

bool ExtractJsonString(const std::string& json,
                       const char* key,
                       std::string& out) {
  const std::string pat = std::string("\"") + key + "\"";
  size_t pos = json.find(pat);
  if (pos == std::string::npos) return false;
  pos = json.find(':', pos + pat.size());
  if (pos == std::string::npos) return false;
  pos = json.find('"', pos + 1);
  if (pos == std::string::npos) return false;
  const size_t end = json.find('"', pos + 1);
  if (end == std::string::npos) return false;
  out = json.substr(pos + 1, end - pos - 1);
  return true;
}

bool ExtractJsonNumber(const std::string& json,
                       const char* key,
                       float& out) {
  const std::string pat = std::string("\"") + key + "\"";
  size_t pos = json.find(pat);
  if (pos == std::string::npos) return false;
  pos = json.find(':', pos + pat.size());
  if (pos == std::string::npos) return false;
  ++pos;
  while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
  if (pos >= json.size()) return false;
  char* endp = nullptr;
  const float val = std::strtof(json.c_str() + pos, &endp);
  if (endp == json.c_str() + pos) return false;
  out = val;
  return true;
}

bool ExtractJsonBool(const std::string& json,
                     const char* key,
                     bool& out) {
  const std::string pat = std::string("\"") + key + "\"";
  size_t pos = json.find(pat);
  if (pos == std::string::npos) return false;
  pos = json.find(':', pos + pat.size());
  if (pos == std::string::npos) return false;
  ++pos;
  while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
  if (json.compare(pos, 4, "true") == 0) {
    out = true;
    return true;
  }
  if (json.compare(pos, 5, "false") == 0) {
    out = false;
    return true;
  }
  return false;
}

RECT ResolveFallbackToastAnchor() noexcept {
  GUITHREADINFO gti{};
  gti.cbSize = sizeof(gti);
  if (GetGUIThreadInfo(GetCurrentThreadId(), &gti) &&
      gti.hwndCaret != nullptr &&
      (gti.rcCaret.right > gti.rcCaret.left ||
       gti.rcCaret.bottom > gti.rcCaret.top)) {
    POINT tl{gti.rcCaret.left, gti.rcCaret.top};
    POINT br{gti.rcCaret.right, gti.rcCaret.bottom};
    if (ClientToScreen(gti.hwndCaret, &tl) &&
        ClientToScreen(gti.hwndCaret, &br)) {
      return RECT{tl.x, tl.y, br.x, br.y};
    }
  }
  POINT pt{};
  if (GetCursorPos(&pt)) {
    return RECT{pt.x + 8, pt.y + 8, pt.x + 8, pt.y + 8};
  }
  return RECT{200, 200, 200, 200};
}

template <typename T>
void SafeRelease(T*& p) noexcept {
  if (p != nullptr) {
    p->Release();
    p = nullptr;
  }
}

// 过长的文字截断，加省略号。keep_tail：保留结尾（预编辑串，光标通常在末尾）。
// 不拆开代理对。
std::wstring Ellipsize(const std::wstring& text, size_t max_units, bool keep_tail) {
  if (text.size() <= max_units || max_units < 2) return text;
  const size_t keep = max_units - 1;
  if (keep_tail) {
    size_t start = text.size() - keep;
    if (start < text.size() && IS_LOW_SURROGATE(text[start])) ++start;
    return L"…" + text.substr(start);
  }
  size_t end = keep;
  if (end > 0 && IS_HIGH_SURROGATE(text[end - 1])) --end;
  return text.substr(0, end) + L"…";
}

// 一个候选最多显示的 UTF-16 码元数；整句候选很长时截断，不把窗口撑出屏幕。
constexpr size_t kMaxCandidateUnits = 28;
constexpr size_t kMaxPreeditUnits = 48;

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
      return L"✦ AI";
    case 2:  // SUZU_AI_LOADING
      return L"AI…";
    case 4:  // SUZU_AI_TRIPPED
      return L"AI 暂停";
    default:
      return L"";
  }
}

// DPI the candidate window should use at the anchor. The window belongs to
// the host's UI thread, so it inherits the host's DPI awareness:
//   unaware        -> 96 (the system scales the bitmap),
//   system aware   -> system DPI,
//   per monitor    -> DPI of the monitor holding the anchor.
// Win10 APIs are looked up at run time so the TIP imports stay minimal.
UINT DpiForAnchor(const RECT& anchor) noexcept {
  using GetThreadCtxFn = void*(WINAPI*)();
  using GetAwarenessFn = int(WINAPI*)(void*);
  using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);

  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  int awareness = -1;  // unknown
  if (user32 != nullptr) {
    auto get_ctx = reinterpret_cast<GetThreadCtxFn>(
        GetProcAddress(user32, "GetThreadDpiAwarenessContext"));
    auto get_aw = reinterpret_cast<GetAwarenessFn>(
        GetProcAddress(user32, "GetAwarenessFromDpiAwarenessContext"));
    if (get_ctx != nullptr && get_aw != nullptr) {
      awareness = get_aw(get_ctx());  // 0 unaware, 1 system, 2 per monitor
    }
  }
  if (awareness == 0) {
    return 96;
  }
  if (awareness == 2) {
    static GetDpiForMonitorFn get_mon_dpi = []() -> GetDpiForMonitorFn {
      HMODULE shcore =
          LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
      return shcore != nullptr ? reinterpret_cast<GetDpiForMonitorFn>(
                                     GetProcAddress(shcore, "GetDpiForMonitor"))
                               : nullptr;
    }();
    if (get_mon_dpi != nullptr) {
      UINT dx = 0, dy = 0;
      HMONITOR mon = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
      if (SUCCEEDED(get_mon_dpi(mon, 0 /*MDT_EFFECTIVE_DPI*/, &dx, &dy)) &&
          dy >= 48) {
        return dy;
      }
    }
  }
  HDC screen = GetDC(nullptr);
  const int dpi = screen != nullptr ? GetDeviceCaps(screen, LOGPIXELSY) : 96;
  if (screen != nullptr) ReleaseDC(nullptr, screen);
  return dpi >= 48 ? static_cast<UINT>(dpi) : 96;
}

// Emoji sequences whose base character also exists in the UI font, such as
// keycaps (9 U+FE0F U+20E3) or U+2764 U+FE0F: font fallback keeps the base in
// Microsoft YaHei and renders the combining marks apart (a box after "9").
// Put the whole sequence in Segoe UI Emoji so it shapes as one glyph.
// 候选注释里的标记（◇ ◈ ❖ 等几何图形与装饰符号）。微软雅黑里这些字大小不一
// （◇ 约半个字宽，◈ 接近整字宽），❖ 还会回退到别的字体，于是首选的 ❖ 比
// 第二个候选的 ◇ 大一倍。统一用 Segoe UI Symbol，几个标记一样大。
bool IsMarkerSymbol(wchar_t ch) noexcept {
  return (ch >= 0x25A0 && ch <= 0x25FF) ||   // Geometric Shapes
         (ch >= 0x2700 && ch <= 0x27BF);     // Dingbats
}

// 暗标记：标记字符后跟 U+FE0E。核心在“模型参与了排序、但首位没变”时这样标。
std::vector<DWRITE_TEXT_RANGE> FindDimMarkers(const std::wstring& text) {
  std::vector<DWRITE_TEXT_RANGE> out;
  for (size_t i = 0; i + 1 < text.size(); ++i) {
    if (IsMarkerSymbol(text[i]) && text[i + 1] == 0xFE0E) {
      out.push_back(DWRITE_TEXT_RANGE{static_cast<UINT32>(i), 2});
    }
  }
  return out;
}

void ApplyEmojiFont(IDWriteTextLayout* layout, const std::wstring& text) {
  const size_t n = text.size();
  for (size_t i = 0; i < n; ++i) {
    size_t base_len =
        (IS_HIGH_SURROGATE(text[i]) && i + 1 < n) ? 2 : 1;
    size_t end = i + base_len;
    bool emoji = false;
    while (end < n && (text[end] == 0xFE0F || text[end] == 0x20E3)) {
      emoji = true;
      ++end;
    }
    if (emoji) {
      layout->SetFontFamilyName(
          L"Segoe UI Emoji",
          DWRITE_TEXT_RANGE{static_cast<UINT32>(i),
                            static_cast<UINT32>(end - i)});
      i = end - 1;
    } else if (IsMarkerSymbol(text[i])) {
      // 标记后面的 U+FE0E（核心用它表示“暗标记”）必须和标记在同一个字体段里，
      // 否则它单独落在微软雅黑里，被画成一个方框。
      size_t mark_end = i + 1;
      if (mark_end < n && text[mark_end] == 0xFE0E) ++mark_end;
      layout->SetFontFamilyName(
          L"Segoe UI Symbol",
          DWRITE_TEXT_RANGE{static_cast<UINT32>(i),
                            static_cast<UINT32>(mark_end - i)});
      i = mark_end - 1;
    } else {
      i += base_len - 1;
    }
  }
}

D2D1_COLOR_F Rgb(BYTE r, BYTE g, BYTE b) noexcept {
  return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f);
}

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
  wc.style = CS_DROPSHADOW;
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
  if (d2d_ == nullptr) {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d_))) {
      d2d_ = nullptr;
      return false;
    }
  }
  if (dwrite_ == nullptr) {
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(&dwrite_)))) {
      dwrite_ = nullptr;
      return false;
    }
  }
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
  return hwnd_ != nullptr;
}

void CandidateWindow::ReloadAppearanceIfNeeded() {
  const ULONGLONG now = GetTickCount64();
  // 文件不存在时（新装默认如此）也按间隔节流，不再每个键都查一次磁盘。
  if (last_appearance_check_ms_ != 0 &&
      now - last_appearance_check_ms_ < kAppearanceCheckIntervalMs) {
    return;
  }
  last_appearance_check_ms_ = now;

  const std::wstring path = GetAppearanceFilePath();
  if (path.empty()) return;

  WIN32_FILE_ATTRIBUTE_DATA attr{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr)) {
    return;
  }
  if (appearance_loaded_ &&
      attr.ftLastWriteTime.dwLowDateTime == appearance_mtime_.dwLowDateTime &&
      attr.ftLastWriteTime.dwHighDateTime == appearance_mtime_.dwHighDateTime) {
    return;
  }

  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) {
    return;
  }
  char buf[4096]{};
  DWORD read_bytes = 0;
  const BOOL ok = ReadFile(f, buf, sizeof(buf) - 1, &read_bytes, nullptr);
  CloseHandle(f);
  if (!ok || read_bytes == 0) {
    return;
  }

  const std::string json(buf, read_bytes);
  AppearanceConfig cfg{};
  std::string layout;
  if (ExtractJsonString(json, "layout", layout)) {
    cfg.vertical = (layout == "vertical");
  }
  float fs = kFontSize;
  if (ExtractJsonNumber(json, "font_size", fs)) {
    cfg.font_size = std::clamp(fs, 12.0f, 24.0f);
  }
  bool show_comment = true;
  if (ExtractJsonBool(json, "show_comment", show_comment)) {
    cfg.show_comment = show_comment;
  }
  std::string theme;
  if (ExtractJsonString(json, "theme", theme)) {
    if (theme == "light") {
      cfg.theme = ThemeMode::kLight;
    } else if (theme == "dark") {
      cfg.theme = ThemeMode::kDark;
    } else {
      cfg.theme = ThemeMode::kSystem;
    }
  }

  appearance_ = cfg;
  appearance_mtime_ = attr.ftLastWriteTime;
  appearance_loaded_ = true;
}

bool CandidateWindow::EnsureTextFormat(UINT dpi) {
  const float desired_font = std::clamp(appearance_.font_size, 12.0f, 24.0f);
  if (format_ != nullptr && format_dpi_ == dpi &&
      format_font_size_ == desired_font) {
    return true;
  }
  SafeRelease(format_);
  scale_ = static_cast<float>(dpi) / 96.0f;
  if (FAILED(dwrite_->CreateTextFormat(
          kFontFamily, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
          DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
          desired_font * scale_, L"zh-CN", &format_))) {
    format_ = nullptr;
    return false;
  }
  format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  format_dpi_ = dpi;
  format_font_size_ = desired_font;
  return true;
}

void CandidateWindow::ReleaseRuns() {
  for (auto& r : runs_) {
    SafeRelease(r.layout);
  }
  runs_.clear();
  has_highlight_ = false;
}

IDWriteTextLayout* CandidateWindow::MakeLayout(const std::wstring& text,
                                               float& width,
                                               float& height) {
  width = 0;
  height = 0;
  IDWriteTextLayout* layout = nullptr;
  if (FAILED(dwrite_->CreateTextLayout(text.c_str(),
                                       static_cast<UINT32>(text.size()),
                                       format_, 8192.0f, 1024.0f, &layout)) ||
      layout == nullptr) {
    return nullptr;
  }
  ApplyEmojiFont(layout, text);
  DWRITE_TEXT_METRICS m{};
  if (SUCCEEDED(layout->GetMetrics(&m))) {
    width = m.widthIncludingTrailingWhitespace;
    height = m.height;
  }
  return layout;
}

namespace {

float FirstBaseline(IDWriteTextLayout* layout) {
  DWRITE_LINE_METRICS lm{};
  UINT32 count = 0;
  if (layout != nullptr && SUCCEEDED(layout->GetLineMetrics(&lm, 1, &count)) &&
      count > 0) {
    return lm.baseline;
  }
  return 0.0f;
}

}  // namespace

IDWriteTextLayout* CandidateWindow::MakeCommentLayout(
    const std::wstring& text,
    IDWriteTextLayout* main_layout,
    float& width,
    float& height,
    float& baseline_dy) {
  baseline_dy = 0;
  IDWriteTextLayout* layout = MakeLayout(text, width, height);
  if (layout == nullptr || format_ == nullptr) {
    return layout;
  }
  const DWRITE_TEXT_RANGE all{0, static_cast<UINT32>(text.size())};
  layout->SetFontSize(format_->GetFontSize() * kCommentScale, all);
  DWRITE_TEXT_METRICS m{};
  if (SUCCEEDED(layout->GetMetrics(&m))) {
    width = m.widthIncludingTrailingWhitespace;
    height = m.height;
  }
  baseline_dy = std::max(0.0f, FirstBaseline(main_layout) - FirstBaseline(layout));
  return layout;
}

void CandidateWindow::Update(const protocol::SnapshotResponse& snapshot,
                             const RECT& anchor_rect,
                             bool has_anchor) {
  if (snapshot.candidates.empty() && snapshot.preedit.empty()) {
    Hide();
    return;
  }
  if (!EnsureCreated()) {
    return;
  }
  if (toast_mode_) {
    KillTimer(hwnd_, kToastTimerId);
    toast_mode_ = false;
  }
  ReloadAppearanceIfNeeded();
  RefreshDarkMode();

  // Without an anchor, a visible window keeps its place: reuse the last caret
  // anchor. Deriving one from the window rect made a window flipped above the
  // caret (bottom of the screen) jump further up every time it grew.
  RECT anchor = anchor_rect;
  const bool visible = IsWindowVisible(hwnd_) != FALSE;
  if (has_anchor) {
    last_anchor_ = anchor_rect;
    has_last_anchor_ = true;
  } else if (visible) {
    if (has_last_anchor_) {
      anchor = last_anchor_;
    } else {
      RECT cur{};
      GetWindowRect(hwnd_, &cur);
      anchor = RECT{cur.left, cur.top - 4, cur.left, cur.top - 4};
    }
  }
  if (!EnsureTextFormat(DpiForAnchor(anchor))) {
    return;
  }
  ReleaseRuns();
  const float s = scale_;
  const float pad_x = kPaddingX * s;
  const float pad_y = kPaddingY * s;
  const float min_line_h =
      std::max(kMinLineHeight, appearance_.font_size * 1.45f) * s;

  float width = pad_x * 2;
  float y = pad_y;

  // Row 1: preedit, AI badge right-aligned.
  std::wstring preedit_w;
  transport::Utf8ToWide(snapshot.preedit, preedit_w);
  preedit_w = Ellipsize(preedit_w, kMaxPreeditUnits, /*keep_tail=*/true);
  Run* badge_run = nullptr;
  float badge_w = 0;
  if (!preedit_w.empty()) {
    float pw = 0, ph = 0;
    float row_h = min_line_h;
    if (IDWriteTextLayout* l = MakeLayout(preedit_w, pw, ph)) {
      runs_.push_back(Run{l, pad_x, y, Role::kPreedit, false});
      row_h = std::max(row_h, ph);
    }
    float row_w = pad_x * 2 + pw;
    const std::wstring badge = BuildAiBadgeText(snapshot.ai_state);
    if (!badge.empty()) {
      float bh = 0;
      if (IDWriteTextLayout* l = MakeLayout(badge, badge_w, bh)) {
        runs_.push_back(Run{l, pad_x + pw + kBadgeGap * s, y, Role::kBadge,
                            false});
        badge_run = &runs_.back();
        row_w += kBadgeGap * s + badge_w;
      }
    }
    width = std::max(width, row_w);
    y += row_h + kRowGap * s;
  }
  const size_t badge_index =
      badge_run != nullptr ? static_cast<size_t>(badge_run - runs_.data())
                           : static_cast<size_t>(-1);

  // Row 2+: candidates laid out horizontally or vertically per appearance.
  if (!snapshot.candidates.empty()) {
    if (!appearance_.vertical) {
      float x = pad_x;
      float row_h = min_line_h;
      // 一行放不下时换行，不让后面的候选跑到窗口或屏幕外面。
      float max_row_w = kMaxWidth * s;
      MONITORINFO mi{};
      mi.cbSize = sizeof(mi);
      if (GetMonitorInfoW(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST),
                          &mi)) {
        max_row_w = std::min(
            max_row_w,
            static_cast<float>(mi.rcWork.right - mi.rcWork.left) * 0.9f);
      }
      const float right_limit = max_row_w - pad_x;
      for (size_t i = 0; i < snapshot.candidates.size(); ++i) {
        const size_t first_run = runs_.size();
        const auto& c = snapshot.candidates[i];
        std::wstring label_w;
        if (!c.label.empty()) {
          transport::Utf8ToWide(c.label, label_w);
        } else {
          label_w = std::to_wstring(i + 1);
        }
        std::wstring text_w;
        transport::Utf8ToWide(c.text, text_w);
        text_w = Ellipsize(text_w, kMaxCandidateUnits, /*keep_tail=*/false);
        const bool selected =
            static_cast<int32_t>(i) == snapshot.highlighted;

        float mw = 0, mh = 0;
        IDWriteTextLayout* main_l =
            MakeLayout(label_w + L". " + text_w, mw, mh);
        if (main_l == nullptr) continue;
        runs_.push_back(Run{main_l, x, y, Role::kCandidate, selected});
        float item_w = mw;
        row_h = std::max(row_h, mh);
        if (appearance_.show_comment && !c.comment.empty()) {
          std::wstring comment_w;
          transport::Utf8ToWide(c.comment, comment_w);
          float cw = 0, ch = 0, dy = 0;
          const float mark_x = x + mw + kCommentGap * s;
          const float mark_w = AddMarkerRuns(comment_w, mark_x, y, mh, selected);
          if (mark_w >= 0) {
            item_w += kCommentGap * s + mark_w;
          } else if (IDWriteTextLayout* l =
                         MakeCommentLayout(comment_w, main_l, cw, ch, dy)) {
            runs_.push_back(Run{l, x + mw + kCommentGap * s, y + dy,
                                Role::kComment, selected});
            runs_.back().dim_ranges = FindDimMarkers(comment_w);
            item_w += kCommentGap * s + cw;
          }
        }
        if (x > pad_x && x + item_w > right_limit) {
          // 换到下一行：把这个候选刚加的各段整体挪过去。
          const float dx = pad_x - x;
          const float dy = row_h + kRowGap * s;
          for (size_t k = first_run; k < runs_.size(); ++k) {
            runs_[k].x += dx;
            runs_[k].y += dy;
          }
          width = std::max(width, x - kItemGap * s + pad_x);
          x = pad_x;
          y += dy;
          row_h = std::max(min_line_h, mh);
        }
        if (selected) {
          has_highlight_ = true;
          hl_left_ = x - 4 * s;
          hl_top_ = y - 2 * s;
          hl_right_ = x + item_w + 4 * s;
          hl_bottom_ = y + mh + 2 * s;
        }
        x += item_w + kItemGap * s;
      }
      width = std::max(width, x - kItemGap * s + pad_x);
      y += row_h;
    } else {
      for (size_t i = 0; i < snapshot.candidates.size(); ++i) {
        const auto& c = snapshot.candidates[i];
        std::wstring label_w;
        if (!c.label.empty()) {
          transport::Utf8ToWide(c.label, label_w);
        } else {
          label_w = std::to_wstring(i + 1);
        }
        std::wstring text_w;
        transport::Utf8ToWide(c.text, text_w);
        text_w = Ellipsize(text_w, kMaxCandidateUnits, /*keep_tail=*/false);
        const bool selected =
            static_cast<int32_t>(i) == snapshot.highlighted;

        float mw = 0, mh = 0;
        IDWriteTextLayout* main_l =
            MakeLayout(label_w + L". " + text_w, mw, mh);
        if (main_l == nullptr) continue;
        runs_.push_back(Run{main_l, pad_x, y, Role::kCandidate, selected});
        float item_w = mw;
        float row_h = std::max(min_line_h, mh);
        if (appearance_.show_comment && !c.comment.empty()) {
          std::wstring comment_w;
          transport::Utf8ToWide(c.comment, comment_w);
          float cw = 0, ch = 0, dy = 0;
          const float mark_x = pad_x + mw + kCommentGap * s;
          const float mark_w = AddMarkerRuns(comment_w, mark_x, y, mh, selected);
          if (mark_w >= 0) {
            item_w += kCommentGap * s + mark_w;
          } else if (IDWriteTextLayout* l =
                         MakeCommentLayout(comment_w, main_l, cw, ch, dy)) {
            runs_.push_back(Run{l, pad_x + mw + kCommentGap * s, y + dy,
                                Role::kComment, selected});
            runs_.back().dim_ranges = FindDimMarkers(comment_w);
            item_w += kCommentGap * s + cw;
            row_h = std::max(row_h, ch + dy);
          }
        }
        if (selected) {
          has_highlight_ = true;
          hl_left_ = pad_x - 4 * s;
          hl_top_ = y - 2 * s;
          hl_right_ = pad_x + item_w + 4 * s;
          hl_bottom_ = y + mh + 2 * s;
        }
        width = std::max(width, pad_x * 2 + item_w);
        y += row_h + (i + 1 < snapshot.candidates.size() ? kVertItemGap * s : 0.0f);
      }
    }
  } else {
    y -= kRowGap * s;
  }

  width = std::clamp(width, kMinWidth * s, kMaxWidth * s);
  if (appearance_.vertical && has_highlight_) {
    hl_right_ = std::max(hl_right_, width - pad_x + 4 * s);
  }
  if (badge_index < runs_.size()) {
    Run& b = runs_[badge_index];
    b.x = std::max(b.x, width - pad_x - badge_w);
  }
  width_ = static_cast<int>(std::ceil(width));
  height_ = static_cast<int>(std::ceil(y + pad_y));

  if (has_anchor || visible) {
    PlaceAt(anchor, width_, height_, true);
    if (pending_show_) KillTimer(hwnd_, kPendingTimerId);
    pending_show_ = false;
  } else {
    // Wait for the host to report a caret position (Reposition); the timer
    // shows the window near the focus window if the host never does.
    pending_show_ = true;
    SetTimer(hwnd_, kPendingTimerId, kPendingTimeoutMs, nullptr);
  }
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void CandidateWindow::PlaceAt(const RECT& anchor_rect,
                              int width,
                              int height,
                              bool show) {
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
  // A pending window was measured without knowing the monitor; if the
  // anchor's DPI differs, the next Update re-measures. Showing now beats
  // waiting for another key.
  last_anchor_ = anchor_rect;
  has_last_anchor_ = true;
  if (pending_show_) KillTimer(hwnd_, kPendingTimerId);
  PlaceAt(anchor_rect, width_, height_, true);
  pending_show_ = false;
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void CandidateWindow::ShowModeToast(bool ascii_mode,
                                    const RECT& anchor_rect,
                                    bool has_anchor) {
  if (!EnsureCreated()) {
    return;
  }
  ReloadAppearanceIfNeeded();

  RefreshDarkMode();
  RECT anchor = has_anchor ? anchor_rect : ResolveFallbackToastAnchor();
  if (!EnsureTextFormat(DpiForAnchor(anchor))) {
    return;
  }

  ReleaseRuns();
  pending_show_ = false;
  toast_mode_ = true;
  KillTimer(hwnd_, kPendingTimerId);

  const float s = scale_;
  const std::wstring label = ascii_mode ? L"英" : L"中";
  float tw = 0, th = 0;
  IDWriteTextLayout* l = MakeLayout(label, tw, th);
  if (l == nullptr) {
    toast_mode_ = false;
    return;
  }

  const float pad_x = 12.0f * s;
  const float pad_y = 6.0f * s;
  const float box_w = std::max(tw + pad_x * 2, 36.0f * s);
  const float box_h = std::max(th + pad_y * 2, 32.0f * s);
  runs_.push_back(Run{l, (box_w - tw) * 0.5f, (box_h - th) * 0.5f,
                      Role::kToast, !ascii_mode});
  width_ = static_cast<int>(std::ceil(box_w));
  height_ = static_cast<int>(std::ceil(box_h));

  PlaceAt(anchor, width_, height_, true);
  SetTimer(hwnd_, kToastTimerId, kToastTimeoutMs, nullptr);
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void CandidateWindow::Hide() {
  pending_show_ = false;
  toast_mode_ = false;
  has_last_anchor_ = false;
  if (hwnd_ != nullptr) {
    KillTimer(hwnd_, kPendingTimerId);
    KillTimer(hwnd_, kToastTimerId);
    ShowWindow(hwnd_, SW_HIDE);
  }
}

void CandidateWindow::Destroy() {
  pending_show_ = false;
  toast_mode_ = false;
  has_last_anchor_ = false;
  // 先销毁窗口（期间可能还会收到 WM_PAINT），再释放绘制资源。
  if (hwnd_ != nullptr) {
    HWND hwnd = hwnd_;
    hwnd_ = nullptr;
    // 窗口过程不能再找回本对象：本对象可能马上被释放。
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    if (GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId()) {
      DestroyWindow(hwnd);
    } else {
      // DestroyWindow 只能在创建窗口的线程上调用，交给那个线程。
      PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
  }
  ReleaseRuns();
  SafeRelease(rt_);
  SafeRelease(format_);
  format_dpi_ = 0;
  format_font_size_ = 0.0f;
  SafeRelease(dwrite_);
  SafeRelease(d2d_);
}

void CandidateWindow::RefreshDarkMode() noexcept {
  // 注册表只在显示或更新时读，不在每次重绘时读。
  dark_ = appearance_.theme == ThemeMode::kDark ||
          (appearance_.theme == ThemeMode::kSystem && IsSystemDarkMode());
}

float CandidateWindow::AddMarkerRuns(const std::wstring& comment, float x,
                                     float y, float line_h, bool selected) {
  // 与 Android 的判断相同：注释只由 ◇ ◈ ❖、空格和 U+FE0E 组成才算标记。
  for (wchar_t ch : comment) {
    if (ch != 0x25C7 && ch != 0x25C8 && ch != 0x2756 && ch != L' ' &&
        ch != 0xFE0E) {
      return -1.0f;
    }
  }
  const float em = format_ != nullptr ? format_->GetFontSize() : 16.0f * scale_;
  const float side = em * kMarkerSide;
  const float gap = em * 0.2f;
  const float top = y + (line_h - side) * 0.5f;
  float w = em * 0.1f;   // 标记比文字注释多留一点距离，不贴着候选字
  const size_t n = comment.size();
  for (size_t i = 0; i < n; ++i) {
    Marker m;
    size_t end = i + 1;
    if (comment[i] == 0x2756) {
      // ❖ 后面（可隔空格）跟 ◇：组合标记
      size_t j = end;
      while (j < n && comment[j] == L' ') ++j;
      if (j < n && comment[j] == 0x25C7) {
        m = Marker::kCombo;
        end = j + 1;
      } else {
        m = Marker::kPetals;
      }
    } else if (comment[i] == 0x25C7) {
      m = Marker::kHollow;
    } else if (comment[i] == 0x25C8) {
      m = Marker::kNested;
    } else {
      continue;  // 空格、单独的 U+FE0E
    }
    bool dim = false;
    if (end < n && comment[end] == 0xFE0E) {
      dim = true;
      ++end;
    }
    Run r;
    r.x = x + w;
    r.y = top;
    r.role = Role::kMarker;
    r.selected = selected;
    r.marker = m;
    r.dim = dim;
    r.side = side;
    runs_.push_back(std::move(r));
    w += side + gap;
    i = end - 1;
  }
  return w > em * 0.1f ? w - gap : 0.0f;
}

void CandidateWindow::DrawMarker(const Run& r, ID2D1SolidColorBrush* brush) {
  if (d2d_ == nullptr || rt_ == nullptr || brush == nullptr) return;
  const float em = r.side / kMarkerSide;
  // 空心菱形的线条：比 Mac 的 0.055 em 粗一些，小字号下也看得清（Android 也给 ◇ 加了描边）。
  const float stroke = std::max(1.0f * scale_, em * 0.075f);
  const float cx = r.x + r.side * 0.5f;
  const float cy = r.y + r.side * 0.5f;
  const float outer = r.side * 0.5f - stroke * 0.5f;
  const float old_opacity = brush->GetOpacity();
  if (r.dim) brush->SetOpacity(0.35f);   // 暗标记：模型参与了排序但没改首位

  auto diamond = [&](float x, float y, float rad, bool fill) {
    ID2D1PathGeometry* g = nullptr;
    if (FAILED(d2d_->CreatePathGeometry(&g)) || g == nullptr) return;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(g->Open(&sink)) && sink != nullptr) {
      sink->BeginFigure(D2D1::Point2F(x, y - rad),
                        fill ? D2D1_FIGURE_BEGIN_FILLED
                             : D2D1_FIGURE_BEGIN_HOLLOW);
      const D2D1_POINT_2F pts[] = {D2D1::Point2F(x + rad, y),
                                   D2D1::Point2F(x, y + rad),
                                   D2D1::Point2F(x - rad, y)};
      sink->AddLines(pts, 3);
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->Close();
      sink->Release();
      if (fill) {
        rt_->FillGeometry(g, brush);
      } else {
        rt_->DrawGeometry(g, brush, stroke);
      }
    }
    g->Release();
  };
  // 四瓣的 ❖：中心偏移 off，每瓣半径 rad，瓣间留缝。
  auto petals = [&](float off, float rad) {
    diamond(cx + off, cy, rad, true);
    diamond(cx - off, cy, rad, true);
    diamond(cx, cy + off, rad, true);
    diamond(cx, cy - off, rad, true);
  };
  const float gap = std::max(0.5f * scale_, stroke * 0.45f);
  switch (r.marker) {
    case Marker::kHollow:
      diamond(cx, cy, outer, false);
      break;
    case Marker::kNested:
      diamond(cx, cy, outer, false);
      diamond(cx, cy, outer * 0.45f, true);
      break;
    case Marker::kPetals: {
      const float full = r.side * 0.5f;
      const float off = full * 0.5f;
      petals(off, std::max(0.5f, off - gap * 0.5f));
      break;
    }
    case Marker::kCombo: {
      // 与 Mac、Android 相同：外框 ◇，里面的 ❖ 半径为外框的一半
      diamond(cx, cy, outer, false);
      const float off = outer * 0.5f / 2.0f;
      petals(off, std::max(0.5f, off - gap * 0.5f));
      break;
    }
  }
  brush->SetOpacity(old_opacity);
}

void CandidateWindow::Paint(HDC hdc) {
  RECT rc{};
  GetClientRect(hwnd_, &rc);
  if (d2d_ == nullptr) return;

  if (rt_ == nullptr) {
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f);
    if (FAILED(d2d_->CreateDCRenderTarget(&props, &rt_))) {
      rt_ = nullptr;
      return;
    }
  }
  if (FAILED(rt_->BindDC(hdc, &rc))) {
    return;
  }

  const bool dark = dark_;
  const D2D1_COLOR_F bg_col = dark ? Rgb(30, 31, 36) : Rgb(252, 252, 253);
  const D2D1_COLOR_F border_col = dark ? Rgb(66, 70, 82) : Rgb(210, 214, 220);
  const D2D1_COLOR_F preedit_col =
      dark ? Rgb(165, 180, 252) : Rgb(55, 65, 81);
  const D2D1_COLOR_F hl_bg_col = dark ? Rgb(59, 76, 118) : Rgb(224, 238, 255);
  const D2D1_COLOR_F hl_fg_col = dark ? Rgb(248, 250, 252) : Rgb(15, 76, 156);
  const D2D1_COLOR_F text_col = dark ? Rgb(226, 232, 240) : Rgb(31, 41, 55);
  const D2D1_COLOR_F comment_col =
      dark ? Rgb(148, 163, 184) : Rgb(107, 114, 128);
  const D2D1_COLOR_F badge_col = dark ? Rgb(192, 132, 252) : Rgb(109, 40, 217);

  ID2D1SolidColorBrush* brush = nullptr;
  rt_->BeginDraw();
  rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
  rt_->Clear(bg_col);
  if (SUCCEEDED(rt_->CreateSolidColorBrush(border_col, &brush))) {
    const float w = static_cast<float>(rc.right - rc.left);
    const float h = static_cast<float>(rc.bottom - rc.top);
    rt_->DrawRectangle(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), brush,
                       1.0f);
    if (has_highlight_) {
      brush->SetColor(hl_bg_col);
      rt_->FillRoundedRectangle(
          D2D1::RoundedRect(
              D2D1::RectF(hl_left_, hl_top_, hl_right_, hl_bottom_),
              4.0f * scale_, 4.0f * scale_),
          brush);
    }
    for (const Run& r : runs_) {
      if (r.role == Role::kMarker) {
        brush->SetColor(r.selected ? hl_fg_col : text_col);
        DrawMarker(r, brush);
        continue;
      }
      if (r.layout == nullptr) continue;
      switch (r.role) {
        case Role::kPreedit:
          brush->SetColor(preedit_col);
          break;
        case Role::kBadge:
          brush->SetColor(badge_col);
          break;
        case Role::kCandidate:
          brush->SetColor(r.selected ? hl_fg_col : text_col);
          break;
        case Role::kComment:
          brush->SetColor(r.selected ? hl_fg_col : comment_col);
          break;
        case Role::kToast:
          brush->SetColor(r.selected ? preedit_col : text_col);
          break;
        case Role::kMarker:
          break;
      }
      // ENABLE_COLOR_FONT draws emoji from color fonts (Segoe UI Emoji) in
      // color; GDI TextOut could only draw their monochrome outlines.
      ID2D1SolidColorBrush* dim = nullptr;
      if (!r.dim_ranges.empty() &&
          SUCCEEDED(rt_->CreateSolidColorBrush(
              brush->GetColor(), D2D1::BrushProperties(0.45f), &dim))) {
        for (const DWRITE_TEXT_RANGE& range : r.dim_ranges) {
          r.layout->SetDrawingEffect(dim, range);
        }
      }
      rt_->DrawTextLayout(D2D1::Point2F(r.x, r.y), r.layout, brush,
                          D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
      if (dim != nullptr) {
        for (const DWRITE_TEXT_RANGE& range : r.dim_ranges) {
          r.layout->SetDrawingEffect(nullptr, range);
        }
        dim->Release();
      }
    }
    brush->Release();
  }
  if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) {
    // 显卡重置、远程桌面切换等：重建后立即重画，否则窗口白着直到下一个键。
    SafeRelease(rt_);
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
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
    return 1;  // Paint() fills the whole client area.
  }
  if (msg == WM_PAINT && self != nullptr) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    self->Paint(hdc);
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
      SafeRelease(self->rt_);
      self->pending_show_ = false;
      self->toast_mode_ = false;
    }
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace suzu::win::tip
