#include "candidate_window.h"

#include <d2d1.h>
#include <dwrite.h>
#include <dwrite_3.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <mutex>
#include <string>

#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::tip {

namespace {

constexpr wchar_t kCandidateWndClass[] = L"SuzuWinCandidateWindow";
constexpr wchar_t kFontFamily[] = L"Microsoft YaHei UI";
// 内置候选字体：安装目录 share\fonts\LXGWNeoXiHei.ttf（霞鹜新晰黑，IPA 字体许可）
constexpr wchar_t kBundledFamily[] = L"LXGW Neo XiHei";
constexpr wchar_t kBundledFontFile[] = L"share\\fonts\\LXGWNeoXiHei.ttf";
// Sizes in pixels at 96 DPI; scaled by the anchor monitor's DPI.
constexpr float kCommentGap = 4.0f;
// 注释字号相对候选字的比例。Mac 候选字 17pt、注释 12pt（约 0.7）。
constexpr float kCommentScale = 0.75f;
constexpr float kRowGap = 6.0f;
constexpr float kBadgeGap = 12.0f;
// AI 标记正方形的边长，按字号的比例。Android 把标记放大到注释字号的 1.25 倍。
constexpr float kMarkerSide = 0.74f;
constexpr int kShadowSteps = 6;
// 翻页箭头与两个箭头之间的距离
constexpr float kPagerGap = 6.0f;
constexpr float kMinWidth = 140.0f;
constexpr float kMaxWidth = 960.0f;
constexpr UINT_PTR kPendingTimerId = 1;
constexpr UINT kPendingTimeoutMs = 150;
constexpr UINT_PTR kToastTimerId = 2;
constexpr UINT kToastTimeoutMs = 850;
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
// 系统“字体平滑”开着且类型是 ClearType。
bool SystemClearType() noexcept {
  BOOL smoothing = FALSE;
  UINT type = 0;
  return SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &smoothing, 0) && smoothing &&
         SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE, 0, &type, 0) &&
         type == FE_FONTSMOOTHINGCLEARTYPE;
}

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

// sys：格式用的是内置字体集合时传系统字体集合，Segoe UI Emoji/Symbol 要到系统集合里找。
void ApplyEmojiFont(IDWriteTextLayout* layout, const std::wstring& text,
                    IDWriteFontCollection* sys) {
  auto use = [&](const wchar_t* family, DWRITE_TEXT_RANGE range) {
    layout->SetFontFamilyName(family, range);
    if (sys != nullptr) layout->SetFontCollection(sys, range);
  };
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
      use(L"Segoe UI Emoji",
          DWRITE_TEXT_RANGE{static_cast<UINT32>(i), static_cast<UINT32>(end - i)});
      i = end - 1;
    } else if (IsMarkerSymbol(text[i])) {
      // 标记后面的 U+FE0E（核心用它表示“暗标记”）必须和标记在同一个字体段里，
      // 否则它单独落在微软雅黑里，被画成一个方框。
      size_t mark_end = i + 1;
      if (mark_end < n && text[mark_end] == 0xFE0E) ++mark_end;
      use(L"Segoe UI Symbol",
          DWRITE_TEXT_RANGE{static_cast<UINT32>(i), static_cast<UINT32>(mark_end - i)});
      i = mark_end - 1;
    } else {
      i += base_len - 1;
    }
  }
}

D2D1_COLOR_F Rgb(BYTE r, BYTE g, BYTE b) noexcept {
  return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f);
}

// 0xRRGGBBAA，带透明度
D2D1_COLOR_F Hex(uint32_t rgba) noexcept {
  return D2D1::ColorF(((rgba >> 24) & 0xFF) / 255.0f, ((rgba >> 16) & 0xFF) / 255.0f,
                      ((rgba >> 8) & 0xFF) / 255.0f, (rgba & 0xFF) / 255.0f);
}

D2D1_COLOR_F Mix(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) noexcept {
  return D2D1::ColorF(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
                      a.b + (b.b - a.b) * t, 1.0f);
}

float Luma(const D2D1_COLOR_F& c) noexcept {
  return 0.299f * c.r + 0.587f * c.g + 0.114f * c.b;
}

// 候选框各部分的颜色。内置的浅色、深色保持原来的样子（序号与候选字同色）；
// 自定义配色与 Mac 一致，序号、注释与 ◇ 标志各用各的颜色。
struct Palette {
  D2D1_COLOR_F bg, border, preedit, hl_bg, hl_fg, text, label, comment, badge,
      marker;
};

Palette BuiltinPalette(bool dark) noexcept {
  Palette p{};
  p.bg = dark ? Rgb(30, 31, 36) : Rgb(252, 252, 253);
  p.border = dark ? Rgb(66, 70, 82) : Rgb(210, 214, 220);
  p.preedit = dark ? Rgb(165, 180, 252) : Rgb(55, 65, 81);
  p.hl_bg = dark ? Rgb(59, 76, 118) : Rgb(224, 238, 255);
  p.hl_fg = dark ? Rgb(248, 250, 252) : Rgb(15, 76, 156);
  p.text = dark ? Rgb(226, 232, 240) : Rgb(31, 41, 55);
  p.label = p.text;
  p.comment = dark ? Rgb(148, 163, 184) : Rgb(107, 114, 128);
  p.badge = dark ? Rgb(192, 132, 252) : Rgb(109, 40, 217);
  p.marker = p.text;
  return p;
}

std::mutex g_wnd_class_mu;
// DllMain 在加载器锁下写入，不能加锁，所以用原子量。
std::atomic<HINSTANCE> g_module_instance{nullptr};
ATOM g_wnd_class_atom = 0;

HINSTANCE ResolveModuleInstance() noexcept {
  HINSTANCE h = g_module_instance.load();
  return h != nullptr ? h : GetModuleHandleW(nullptr);
}

// SuzuTIP.dll 装在 <安装目录>\tip\<arch>\（或 payload\<arch>\），往上两级是安装目录。
std::wstring BundledFontPath() {
  wchar_t buf[MAX_PATH * 2] = {};
  const DWORD n = GetModuleFileNameW(ResolveModuleInstance(), buf, static_cast<DWORD>(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) return {};
  std::wstring p(buf, n);
  for (int up = 0; up < 3; ++up) {   // 去掉文件名和两级目录
    const size_t slash = p.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    p.resize(slash);
  }
  return p + L"\\" + kBundledFontFile;
}

// 把内置字体文件做成私有字体集合（需要 Windows 10 1703 起的 IDWriteFactory5）。失败返回 nullptr。
IDWriteFontCollection* LoadBundledFonts(IDWriteFactory* factory) {
  if (factory == nullptr) return nullptr;
  const std::wstring path = BundledFontPath();
  if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return nullptr;
  IDWriteFactory5* f5 = nullptr;
  if (FAILED(factory->QueryInterface(__uuidof(IDWriteFactory5), reinterpret_cast<void**>(&f5)))) {
    return nullptr;
  }
  IDWriteFontSetBuilder1* builder = nullptr;
  IDWriteFontFile* file = nullptr;
  IDWriteFontSet* set = nullptr;
  IDWriteFontCollection1* collection = nullptr;
  if (SUCCEEDED(f5->CreateFontSetBuilder(&builder)) &&
      SUCCEEDED(f5->CreateFontFileReference(path.c_str(), nullptr, &file)) &&
      SUCCEEDED(builder->AddFontFile(file)) && SUCCEEDED(builder->CreateFontSet(&set))) {
    if (FAILED(f5->CreateFontCollectionFromFontSet(set, &collection))) collection = nullptr;
  }
  SafeRelease(set);
  SafeRelease(file);
  SafeRelease(builder);
  SafeRelease(f5);
  // 集合里找不到这个家族名（文件坏了或换了版本）就当没加载
  if (collection != nullptr) {
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(collection->FindFamilyName(kBundledFamily, &index, &exists)) || !exists) {
      SafeRelease(collection);
    }
  }
  return collection;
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
      // 分层窗口：内容由 Render 用 UpdateLayeredWindow 整块送出，带每像素透明度。
      // 候选窗不处理鼠标点击，直接加 WS_EX_TRANSPARENT 让整窗跨进程点击穿透（W5）。
      WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT,
      kCandidateWndClass, L"", WS_POPUP, 0, 0, 200, 48, nullptr, nullptr,
      ResolveModuleInstance(), this);
  return hwnd_ != nullptr;
}

bool CandidateWindow::EnsureTextFormat(UINT dpi) {
  const float desired_font = std::clamp(appearance_.font_size, 12.0f, 24.0f);
  if (!bundled_fonts_tried_) {
    bundled_fonts_tried_ = true;
    bundled_fonts_ = LoadBundledFonts(dwrite_);
    if (bundled_fonts_ != nullptr && FAILED(dwrite_->GetSystemFontCollection(&system_fonts_))) {
      system_fonts_ = nullptr;
    }
  }
  // 没选字体时用内置的霞鹜新晰黑；内置字体加载不了（旧系统、文件缺失）退回微软雅黑。
  // 显式选了霞鹜新晰黑也走内置副本，系统里没装也能用。
  std::wstring family = appearance_.font_family;
  if (family.empty()) family = bundled_fonts_ != nullptr ? kBundledFamily : kFontFamily;
  IDWriteFontCollection* collection = family == kBundledFamily ? bundled_fonts_ : nullptr;
  const int weight = std::clamp(appearance_.font_weight, 100, 900);
  if (format_ != nullptr && format_dpi_ == dpi &&
      format_font_size_ == desired_font && format_family_ == family &&
      format_font_weight_ == weight) {
    return true;
  }
  SafeRelease(format_);
  scale_ = static_cast<float>(dpi) / 96.0f;
  // 系统里没有这个字体时 DirectWrite 自动回退，不会失败。
  if (FAILED(dwrite_->CreateTextFormat(
          family.c_str(), collection, static_cast<DWRITE_FONT_WEIGHT>(weight),
          DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
          desired_font * scale_, L"zh-CN", &format_))) {
    format_ = nullptr;
    return false;
  }
  format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  format_dpi_ = dpi;
  format_font_size_ = desired_font;
  format_font_weight_ = weight;
  format_family_ = family;
  format_bundled_ = collection != nullptr;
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
  ApplyEmojiFont(layout, text, format_bundled_ ? system_fonts_ : nullptr);
  DWRITE_TEXT_METRICS m{};
  if (SUCCEEDED(layout->GetMetrics(&m))) {
    width = m.widthIncludingTrailingWhitespace;
    height = m.height;
  }
  return layout;
}

IDWriteTextLayout* CandidateWindow::MakeCandidateLayout(
    const std::wstring& label,
    const std::wstring& text,
    bool selected,
    float& width,
    float& height) {
  width = 0;
  height = 0;
  const UINT32 label_len = static_cast<UINT32>(label.size());
  const float label_size = std::clamp(appearance_.label_font_size, 9.0f, 24.0f);
  const int label_weight = appearance_.LabelWeight();
  const int highlight_weight = appearance_.HighlightWeight();
  // 建一段“序号 + 文字”的排版，序号字号、字重与高亮字重照外观设置
  auto build = [&](const std::wstring& body) -> IDWriteTextLayout* {
    const std::wstring all = label + body;
    IDWriteTextLayout* l = nullptr;
    if (FAILED(dwrite_->CreateTextLayout(all.c_str(),
                                         static_cast<UINT32>(all.size()),
                                         format_, 8192.0f, 1024.0f, &l)) ||
        l == nullptr) {
      return nullptr;
    }
    ApplyEmojiFont(l, all, format_bundled_ ? system_fonts_ : nullptr);
    if (label_len > 0 && label_size != format_font_size_) {
      l->SetFontSize(label_size * scale_, DWRITE_TEXT_RANGE{0, label_len});
    }
    // 字重：整段先按候选文字（format_），序号、高亮词不同时再单独设
    if (label_len > 0 && label_weight != format_font_weight_) {
      l->SetFontWeight(static_cast<DWRITE_FONT_WEIGHT>(label_weight),
                       DWRITE_TEXT_RANGE{0, label_len});
    }
    if (selected && !body.empty() && highlight_weight != format_font_weight_) {
      l->SetFontWeight(static_cast<DWRITE_FONT_WEIGHT>(highlight_weight),
                       DWRITE_TEXT_RANGE{label_len, static_cast<UINT32>(body.size())});
    }
    return l;
  };
  IDWriteTextLayout* layout = build(text);
  if (layout == nullptr) return nullptr;
  DWRITE_TEXT_METRICS m{};
  if (SUCCEEDED(layout->GetMetrics(&m))) {
    width = m.widthIncludingTrailingWhitespace;
    height = m.height;
  }
  // emoji（Segoe UI Emoji）和回退字体的行高比主字体大，会把这一格撑高、文字下移。
  // 比同样序号加一个汉字的行高还高时，改用这个行高与基线，各候选一样高。
  if (IDWriteTextLayout* ref = build(L"\u5B57")) {
    DWRITE_LINE_METRICS lm{};
    UINT32 count = 0;
    if (SUCCEEDED(ref->GetLineMetrics(&lm, 1, &count)) && count > 0 &&
        height > lm.height + 0.5f &&
        SUCCEEDED(layout->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,
                                         lm.height, lm.baseline)) &&
        SUCCEEDED(layout->GetMetrics(&m))) {
      width = m.widthIncludingTrailingWhitespace;
      height = m.height;
    }
    ref->Release();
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
  // 不显示输入码行时，没有候选就没有可显示的内容
  if (!appearance_.show_preedit && snapshot.candidates.empty()) {
    Hide();
    return;
  }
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
  const AppearanceConfig& ap = appearance_;
  const float pad_x = ap.panel_padding_x * s;
  const float pad_y = ap.panel_padding_y * s;
  // 每个候选是一个“格子”：左右各留 item_padding_x 的一半，高至少 item_height，
  // 高亮块填满格子；格子之间隔 item_spacing。与 Mac 的候选栏一致。
  const float cell_pad = ap.item_padding_x * 0.5f * s;
  const float spacing = ap.item_spacing * s;
  const float min_cell_h = ap.item_height * s;
  const float row_gap = kRowGap * s;
  has_rows_ = !snapshot.candidates.empty();

  float width = (pad_x + cell_pad) * 2;
  float y = pad_y;

  // Row 1: preedit (aligned with candidate text), AI badge right-aligned.
  // 外观里关掉“显示输入码”时整行（连同 AI 标识）都不画，宿主里的组字照常显示。
  std::wstring preedit_w;
  transport::Utf8ToWide(snapshot.preedit, preedit_w);
  preedit_w = Ellipsize(preedit_w, kMaxPreeditUnits, /*keep_tail=*/true);
  float badge_w = 0;
  size_t badge_index = static_cast<size_t>(-1);
  if (ap.show_preedit && !preedit_w.empty()) {
    float pw = 0, ph = 0;
    IDWriteTextLayout* pl = MakeLayout(preedit_w, pw, ph);
    const float row_h = std::max(min_cell_h, ph);
    const float ty = y + (row_h - ph) * 0.5f;
    if (pl != nullptr) {
      runs_.push_back(Run{pl, pad_x + cell_pad, ty, Role::kPreedit, false});
    }
    float row_w = (pad_x + cell_pad) * 2 + pw;
    const std::wstring badge = ap.show_ai_badge ? BuildAiBadgeText(snapshot.ai_state) : std::wstring{};
    if (!badge.empty()) {
      float bh = 0;
      if (IDWriteTextLayout* l = MakeLayout(badge, badge_w, bh)) {
        runs_.push_back(Run{l, pad_x + cell_pad + pw + kBadgeGap * s,
                            y + (row_h - bh) * 0.5f, Role::kBadge, false});
        badge_index = runs_.size() - 1;
        row_w += kBadgeGap * s + badge_w;
      }
    }
    width = std::max(width, row_w);
    y += row_h + row_gap;
  }

  // 放一个候选：格子左上角 (cell_x, cell_y)，返回格子的宽和高。
  auto add_candidate = [&](size_t i, float cell_x, float cell_y, float& cell_w,
                           float& cell_h) -> bool {
    const auto& c = snapshot.candidates[i];
    std::wstring label_w;
    if (!c.label.empty()) {
      transport::Utf8ToWide(c.label, label_w);
    } else {
      label_w = std::to_wstring(i + 1);
    }
    label_w += L". ";
    std::wstring text_w;
    transport::Utf8ToWide(c.text, text_w);
    text_w = Ellipsize(text_w, kMaxCandidateUnits, /*keep_tail=*/false);
    const bool selected = static_cast<int32_t>(i) == snapshot.highlighted;

    float mw = 0, mh = 0;
    IDWriteTextLayout* main_l =
        MakeCandidateLayout(label_w, text_w, selected, mw, mh);
    if (main_l == nullptr) return false;
    cell_h = std::max(min_cell_h, mh);
    const float tx = cell_x + cell_pad;
    const float ty = cell_y + (cell_h - mh) * 0.5f;
    Run run{main_l, tx, ty, Role::kCandidate, selected};
    run.label_len = static_cast<UINT32>(label_w.size());
    runs_.push_back(std::move(run));
    float item_w = mw;
    if (ap.show_comment && !c.comment.empty()) {
      std::wstring comment_w;
      transport::Utf8ToWide(c.comment, comment_w);
      // 文字注释（拼音等）在前，推理标识画成图形跟在后面，两者各有开关
      const CommentParts parts = SplitComment(comment_w, ap);
      float cw = 0, ch = 0, dy = 0;
      if (!parts.text.empty()) {
        if (IDWriteTextLayout* l =
                MakeCommentLayout(parts.text, main_l, cw, ch, dy)) {
          runs_.push_back(Run{l, tx + item_w + kCommentGap * s, ty + dy,
                              Role::kComment, selected});
          runs_.back().dim_ranges = FindDimMarkers(parts.text);
          item_w += kCommentGap * s + cw;
          cell_h = std::max(cell_h, (ty - cell_y) + dy + ch);
        }
      }
      if (!parts.marks.empty()) {
        const float mark_w = AddMarkerRuns(
            parts.marks, tx + item_w + kCommentGap * s, ty, mh, selected);
        if (mark_w >= 0) item_w += kCommentGap * s + mark_w;
      }
    }
    cell_w = item_w + cell_pad * 2;
    if (selected) {
      has_highlight_ = true;
      hl_left_ = cell_x;
      hl_top_ = cell_y;
      hl_right_ = cell_x + cell_w;
      hl_bottom_ = cell_y + cell_h;
    }
    return true;
  };

  // 翻页箭头：有上一页或下一页时显示，没有的那个方向画淡。
  const bool show_pager = ap.show_pagination && !snapshot.candidates.empty() &&
                          (snapshot.page_no > 0 || !snapshot.is_last_page);
  size_t pager_first = static_cast<size_t>(-1);
  float pager_w = 0, pager_h = 0;
  if (show_pager) {
    float w1 = 0, h1 = 0, w2 = 0, h2 = 0;
    IDWriteTextLayout* prev = MakeLayout(L"‹", w1, h1);
    IDWriteTextLayout* next = MakeLayout(L"›", w2, h2);
    if (prev != nullptr && next != nullptr) {
      pager_first = runs_.size();
      Run a{prev, 0, 0, Role::kPager, false};
      a.dim = snapshot.page_no == 0;
      Run b{next, w1 + kPagerGap * s, 0, Role::kPager, false};
      b.dim = snapshot.is_last_page;
      runs_.push_back(std::move(a));
      runs_.push_back(std::move(b));
      pager_w = w1 + kPagerGap * s + w2;
      pager_h = std::max(h1, h2);
    } else {
      SafeRelease(prev);
      SafeRelease(next);
    }
  }
  auto place_pager = [&](float x, float row_top, float row_h) {
    if (pager_first >= runs_.size()) return;
    const float ty = row_top + (row_h - pager_h) * 0.5f;
    runs_[pager_first].x += x;
    runs_[pager_first].y = ty;
    runs_[pager_first + 1].x += x;
    runs_[pager_first + 1].y = ty;
  };

  // Row 2+: candidates laid out horizontally or vertically per appearance.
  if (!snapshot.candidates.empty()) {
    if (!ap.vertical) {
      float x = pad_x;
      float row_top = y;
      float row_h = 0;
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
        float cw = 0, ch = 0;
        if (!add_candidate(i, x, row_top, cw, ch)) continue;
        if (x > pad_x && x + cw > right_limit) {
          // 换到下一行：把这个候选刚加的各段整体挪过去。
          const float dx = pad_x - x;
          const float dy = row_h + row_gap;
          for (size_t k = first_run; k < runs_.size(); ++k) {
            runs_[k].x += dx;
            runs_[k].y += dy;
          }
          if (static_cast<int32_t>(i) == snapshot.highlighted && has_highlight_) {
            hl_left_ += dx;
            hl_right_ += dx;
            hl_top_ += dy;
            hl_bottom_ += dy;
          }
          width = std::max(width, x - spacing + pad_x);
          x = pad_x;
          row_top += dy;
          row_h = 0;
        }
        row_h = std::max(row_h, ch);
        x += cw + spacing;
      }
      float x_end = x - spacing;
      if (show_pager && pager_first < runs_.size()) {
        place_pager(x_end + spacing + cell_pad, row_top, row_h);
        x_end += spacing + cell_pad * 2 + pager_w;
      }
      width = std::max(width, x_end + pad_x);
      y = row_top + row_h;
    } else {
      float last_top = y, last_h = 0, last_w = 0;
      for (size_t i = 0; i < snapshot.candidates.size(); ++i) {
        float cw = 0, ch = 0;
        if (!add_candidate(i, pad_x, y, cw, ch)) continue;
        width = std::max(width, pad_x * 2 + cw);
        last_top = y;
        last_h = ch;
        last_w = cw;
        y += ch + spacing;
      }
      y -= spacing;
      if (show_pager && pager_first < runs_.size()) {
        // 竖排：箭头靠右放在最后一行，先留够宽度，最后再贴到右边。
        width = std::max(width, pad_x * 2 + last_w + spacing + cell_pad * 2 + pager_w);
        place_pager(0, last_top, last_h);
      }
    }
  } else {
    y -= row_gap;
  }

  width = std::clamp(width, kMinWidth * s, kMaxWidth * s);
  if (ap.vertical && has_highlight_) {
    hl_right_ = width - pad_x;
  }
  if (badge_index < runs_.size()) {
    Run& b = runs_[badge_index];
    b.x = std::max(b.x, width - pad_x - cell_pad - badge_w);
  }
  if (ap.vertical && pager_first < runs_.size()) {
    const float px = width - pad_x - cell_pad - pager_w;
    runs_[pager_first].x += px;
    runs_[pager_first + 1].x += px;
  }
  width_ = static_cast<int>(std::ceil(width));
  height_ = static_cast<int>(std::ceil(y + pad_y));

  UpdateCanvas();
  if (has_anchor || visible) {
    // 先算位置，通过 UpdateLayeredWindow 一次原子提交位置与尺寸，避免边距变化闪错位（W6）
    const POINT pos = ComputeWindowPos(anchor, width_, height_);
    Render(&pos);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (pending_show_) KillTimer(hwnd_, kPendingTimerId);
    pending_show_ = false;
  } else {
    Render();
    // Wait for the host to report a caret position (Reposition); the timer
    // shows the window near the focus window if the host never does.
    pending_show_ = true;
    SetTimer(hwnd_, kPendingTimerId, kPendingTimeoutMs, nullptr);
  }
  UpdateAnimationTimer();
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
  // A pending window was measured without knowing the monitor; if the
  // anchor's DPI differs, the next Update re-measures. Showing now beats
  // waiting for another key.
  last_anchor_ = anchor_rect;
  has_last_anchor_ = true;
  if (pending_show_) KillTimer(hwnd_, kPendingTimerId);
  PlaceAt(anchor_rect, width_, height_, true);
  pending_show_ = false;
  UpdateAnimationTimer();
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
  has_rows_ = false;
  const float box_w = std::max(tw + pad_x * 2, 36.0f * s);
  const float box_h = std::max(th + pad_y * 2, 32.0f * s);
  runs_.push_back(Run{l, (box_w - tw) * 0.5f, (box_h - th) * 0.5f,
                      Role::kToast, !ascii_mode});
  width_ = static_cast<int>(std::ceil(box_w));
  height_ = static_cast<int>(std::ceil(box_h));

  UpdateCanvas();
  const POINT pos = ComputeWindowPos(anchor, width_, height_);
  Render(&pos);
  SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  SetTimer(hwnd_, kToastTimerId, kToastTimeoutMs, nullptr);
  UpdateAnimationTimer();
}

void CandidateWindow::Hide() {
  pending_show_ = false;
  toast_mode_ = false;
  has_last_anchor_ = false;
  if (hwnd_ != nullptr) {
    KillTimer(hwnd_, kPendingTimerId);
    KillTimer(hwnd_, kToastTimerId);
    KillTimer(hwnd_, kAnimTimerId);
    ShowWindow(hwnd_, SW_HIDE);
  }
  anim_timer_ = false;
}

void CandidateWindow::Destroy() {
  pending_show_ = false;
  toast_mode_ = false;
  has_last_anchor_ = false;
  skin_.CancelAsync();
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
  anim_timer_ = false;
  skin_.ReleaseDeviceResources();
  SafeRelease(rt_);
  ReleaseDib();
  SafeRelease(format_);
  format_dpi_ = 0;
  format_font_size_ = 0.0f;
  SafeRelease(bundled_fonts_);
  SafeRelease(system_fonts_);
  bundled_fonts_tried_ = false;
  format_bundled_ = false;
  SafeRelease(dwrite_);
  SafeRelease(d2d_);
}

void CandidateWindow::RefreshDarkMode() noexcept {
  // 注册表只在显示或更新时读，不在每次重绘时读。自定义配色不看深浅色。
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
  // 外观可调大小（中心高度不变）和偏移，与 Mac 的 BadgeGlyph 一致
  const skin::BadgeMetrics bm = skin::BadgeLayout(
      em, kMarkerSide, y, line_h, scale_, appearance_.badge_scale, appearance_.badge_offset_x,
      appearance_.badge_offset_y, kCommentGap);
  const float side = bm.side;
  const float gap = bm.gap;
  const float top = bm.top;
  float w = bm.lead;
  int count = 0;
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
    ++count;
    i = end - 1;
  }
  return count > 0 ? std::max(0.0f, w - gap) : 0.0f;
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

void CandidateWindow::Render(const POINT* dst_pos) {
  if (hwnd_ == nullptr || d2d_ == nullptr || width_ <= 0 || height_ <= 0) {
    return;
  }
  const int full_w = width_ + margin_left_ + margin_right_;
  const int full_h = height_ + margin_top_ + margin_bottom_;

  HDC screen = GetDC(nullptr);
  if (!EnsureDib(screen, full_w, full_h)) {
    ReleaseDC(nullptr, screen);
    return;
  }
  HDC mem = dib_dc_;

  const Palette pal = [&] {
    Palette p = (appearance_.theme != ThemeMode::kCustom) ? BuiltinPalette(dark_) : [&] {
      Palette c{};
      c.bg = Hex(appearance_.panel_bg);
      c.hl_bg = Hex(appearance_.highlight_bg);
      c.text = Hex(appearance_.text);
      c.hl_fg = Hex(appearance_.highlight_text);
      c.label = Hex(appearance_.label);
      c.comment = Hex(appearance_.comment);
      c.preedit = c.text;
      c.marker = c.comment;
      c.border = Mix(c.bg, c.text, 0.16f);
      // AI 标志用高亮色；高亮背景太接近面板底色（浅色高亮块）时改用高亮文字色。
      c.badge = std::fabs(Luma(c.hl_bg) - Luma(c.bg)) >=
                        std::fabs(Luma(c.hl_fg) - Luma(c.bg))
                    ? c.hl_bg
                    : c.hl_fg;
      return c;
    }();
    if (appearance_.has_ai_badge_color) {
      p.badge = Hex(appearance_.ai_badge_color);
    }
    return p;
  }();
  const float s = scale_;
  const float w = static_cast<float>(width_);
  const float h = static_cast<float>(height_);
  const float radius =
      std::min(std::clamp(appearance_.corner_radius, 0.0f, 16.0f) * s,
               std::min(w, h) * 0.5f);
  const AppearanceConfig& ap = appearance_;
  const double elapsed = AnimationElapsed();
  last_scroll_px_ = skin_.ScrollPixelOffset(ap, w, h, elapsed, s);
  last_widget_frame_ = (has_rows_ && !toast_mode_ && skin_.HasWidget())
                           ? skin_.WidgetFrameIndex(elapsed)
                           : 0;

  for (int attempt = 0; attempt < 2; ++attempt) {
    if (rt_ == nullptr) {
      const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
          D2D1_RENDER_TARGET_TYPE_DEFAULT,
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                            D2D1_ALPHA_MODE_PREMULTIPLIED),
          96.0f, 96.0f);
      if (FAILED(d2d_->CreateDCRenderTarget(&props, &rt_))) {
        rt_ = nullptr;
        break;
      }
    }
    const RECT rc{0, 0, full_w, full_h};
    if (FAILED(rt_->BindDC(mem, &rc))) {
      break;
    }
    ID2D1SolidColorBrush* brush = nullptr;
    ID2D1SolidColorBrush* label_brush = nullptr;
    ID2D1SolidColorBrush* label_hl_brush = nullptr;
    rt_->BeginDraw();
    rt_->Clear(D2D1::ColorF(0, 0, 0, 0));
    // 文字都画在面板里。面板底色不透明时，背景图、高亮块叠上去仍不透明，可以用 ClearType；
    // 底色半透明时 ClearType 会在透出的地方留下彩边，用灰度抗锯齿。系统关了 ClearType 也用灰度。
    rt_->SetTextAntialiasMode(pal.bg.a >= 1.0f && SystemClearType()
                                  ? D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE
                                  : D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt_->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(margin_left_),
                                                    static_cast<float>(margin_top_)));
    if (SUCCEEDED(rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0), &brush))) {
      rt_->CreateSolidColorBrush(pal.label, &label_brush);
      rt_->CreateSolidColorBrush(pal.hl_fg, &label_hl_brush);
      // 自定义阴影（模糊后贴图）：shape 向四周扩 spread，圆角跟着加大
      auto custom_shadow = [&](int slot, const ShadowStyle& st, float l, float t, float r,
                               float b, float corner) {
        const float sp = std::round(st.spread * s);
        skin_.DrawShadow(rt_, slot,
                         skin::RectF{std::round(l) - sp, std::round(t) - sp,
                                     std::round(r) + sp, std::round(b) + sp},
                         corner + sp, st.radius * s, st.color, std::round(st.offset_x * s),
                         std::round(st.offset_y * s));
      };
      if (ap.shadow_mode == ShadowMode::kSystem) {
        // 系统样式阴影：由外向内一圈圈叠半透明的圆角矩形，略向下偏。
        for (int k = kShadowSteps; k >= 1; --k) {
          const float e = static_cast<float>(sys_shadow_) * k / kShadowSteps;
          brush->SetColor(D2D1::ColorF(0, 0, 0, 0.022f));
          rt_->FillRoundedRectangle(
              D2D1::RoundedRect(D2D1::RectF(-e, -e + e * 0.3f, w + e, h + e * 1.3f),
                                radius + e, radius + e),
              brush);
        }
      } else if (ap.shadow_mode == ShadowMode::kCustom) {
        custom_shadow(0, ap.shadow, 0, 0, w, h, radius);
      }
      brush->SetColor(pal.bg);
      rt_->FillRoundedRectangle(
          D2D1::RoundedRect(D2D1::RectF(0, 0, w, h), radius, radius), brush);
      const float hl_r = std::min(radius, (hl_bottom_ - hl_top_) * 0.5f);
      const bool art = ap.decorations_enabled && skin_.HasBackground();
      const bool hl_shadow = has_highlight_ && ap.highlight_shadow && !toast_mode_;
      if (art || hl_shadow) {
        // 背景图、蒙版和选中候选的阴影都裁在面板的圆角里
        PanelClip clip(d2d_, rt_, w, h, radius);
        if (art) skin_.DrawBackground(rt_, ap, w, h, elapsed, s);
        if (hl_shadow) {
          custom_shadow(1, ap.hl_shadow, hl_left_, hl_top_, hl_right_, hl_bottom_, hl_r);
        }
      }
      // 细边线：提示框，以及没有自定义描边时的系统样式（与原来的外观一致）
      if (toast_mode_ || (!ap.HasBorder() && ap.shadow_mode == ShadowMode::kSystem)) {
        brush->SetColor(pal.border);
        rt_->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f),
                              std::max(0.0f, radius - 0.5f),
                              std::max(0.0f, radius - 0.5f)),
            brush, 1.0f);
      }
      if (has_highlight_) {
        brush->SetColor(pal.hl_bg);
        rt_->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(hl_left_, hl_top_, hl_right_, hl_bottom_), hl_r, hl_r),
            brush);
      }
      for (const Run& r : runs_) {
        if (r.role == Role::kMarker) {
          brush->SetColor(r.selected ? pal.hl_fg : pal.marker);
          DrawMarker(r, brush);
          continue;
        }
        if (r.layout == nullptr) continue;
        float opacity = 1.0f;
        switch (r.role) {
          case Role::kPreedit:
            brush->SetColor(pal.preedit);
            break;
          case Role::kBadge:
            brush->SetColor(pal.badge);
            break;
          case Role::kCandidate:
            brush->SetColor(r.selected ? pal.hl_fg : pal.text);
            break;
          case Role::kComment:
            brush->SetColor(r.selected ? pal.hl_fg : pal.comment);
            break;
          case Role::kToast:
            brush->SetColor(r.selected ? pal.preedit : pal.text);
            break;
          case Role::kPager:
            brush->SetColor(pal.label);
            if (r.dim) opacity = 0.3f;
            break;
          case Role::kMarker:
            break;
        }
        brush->SetOpacity(opacity);
        // 序号用序号颜色（选中时用高亮文字色）
        ID2D1SolidColorBrush* lb = r.selected ? label_hl_brush : label_brush;
        const DWRITE_TEXT_RANGE label_range{0, r.label_len};
        if (r.role == Role::kCandidate && r.label_len > 0 && lb != nullptr) {
          r.layout->SetDrawingEffect(lb, label_range);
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
        if (r.role == Role::kCandidate && r.label_len > 0 && lb != nullptr) {
          r.layout->SetDrawingEffect(nullptr, label_range);
        }
        brush->SetOpacity(1.0f);
      }
      // 自上而下：描边、边缘装饰、挂件。提示框只沿用细边线，不带装饰。
      if (!toast_mode_) {
        if (ap.HasBorder()) {
          brush->SetColor(Hex(ap.border_color));
          DrawPanelBorder(d2d_, rt_, brush, ap, w, h, radius, s);
        }
        if (ap.decorations_enabled && skin_.HasFrame()) skin_.DrawFrame(rt_, ap, w, h, s);
        skin::RectF widget{};
        if (ap.decorations_enabled && has_rows_ && skin_.WidgetRect(ap, w, s, widget)) {
          skin_.DrawWidget(rt_, ap, widget, elapsed);
        }
      }
    }
    SafeRelease(label_hl_brush);
    SafeRelease(label_brush);
    SafeRelease(brush);
    const HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
      // 显卡重置、远程桌面切换等：重建绘制目标再画一次。
      skin_.ReleaseDeviceResources();
      SafeRelease(rt_);
      continue;
    }
    break;
  }

  POINT src{0, 0};
  SIZE size{full_w, full_h};
  BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
  POINT pos_copy{};
  POINT* ppt_dst = nullptr;
  if (dst_pos != nullptr) {
    pos_copy = *dst_pos;
    ppt_dst = &pos_copy;
  }
  UpdateLayeredWindow(hwnd_, screen, ppt_dst, &size, mem, &src, 0, &blend,
                      ULW_ALPHA);
  ReleaseDC(nullptr, screen);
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
    return 1;  // 分层窗口的内容由 Render() 整块送出。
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
  if (self != nullptr) {
    LRESULT handled = 0;
    if (self->HandleSkinMessage(hwnd, msg, wparam, lparam, handled)) return handled;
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
      self->anim_timer_ = false;
      self->skin_.ReleaseDeviceResources();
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
