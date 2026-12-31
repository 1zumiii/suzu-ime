#include "candidate_window_helpers.h"

#include <dwrite_3.h>

#include <fstream>
#include <iterator>
#include <mutex>

namespace suzu::win::tip {

namespace {

// 内置候选字体：安装目录 share\fonts\LXGWNeoXiHei.ttf（霞鹜新晰黑，IPA 字体许可）
constexpr wchar_t kBundledFamily[] = L"LXGW Neo XiHei";
constexpr wchar_t kBundledFontFile[] = L"fonts\\LXGWNeoXiHei.ttf";

struct PixelFont {
  const wchar_t* family;
  const wchar_t* file;
};
constexpr PixelFont kPixelFonts[] = {
    {L"Fusion Pixel 10px Prop zh-Hans", L"fonts\\fusion-pixel-10px-proportional-zh_hans.ttf.woff2"},
    {L"Fusion Pixel 12px Prop zh-Hans", L"fonts\\fusion-pixel-12px-proportional-zh_hans.ttf.woff2"},
};

// woff2 在内存里解开，加进 builder
bool AddPacked(IDWriteFactory5* f5, IDWriteInMemoryFontFileLoader* loader, IDWriteFontSetBuilder1* builder, const std::wstring& path) {
  std::ifstream in(path.c_str(), std::ios::binary);
  const std::vector<char> packed((std::istreambuf_iterator<char>(in)), {});
  if (packed.empty()) return false;
  IDWriteFontFileStream* stream = nullptr;
  if (FAILED(f5->UnpackFontFile(DWRITE_CONTAINER_TYPE_WOFF2, packed.data(), static_cast<UINT32>(packed.size()), &stream))) return false;
  UINT64 size = 0;
  const void* data = nullptr;
  void* context = nullptr;
  IDWriteFontFile* file = nullptr;
  bool ok = false;
  if (SUCCEEDED(stream->GetFileSize(&size)) && SUCCEEDED(stream->ReadFileFragment(&data, 0, size, &context))) {
    // 不给所有者，加载器自己留一份
    ok = SUCCEEDED(loader->CreateInMemoryFontFileReference(f5, data, static_cast<UINT32>(size), nullptr, &file)) && SUCCEEDED(builder->AddFontFile(file));
    stream->ReleaseFileFragment(context);
  }
  SafeRelease(file);
  SafeRelease(stream);
  return ok;
}

}  // namespace

std::wstring FindSharedPath(const wchar_t* relative) {
  wchar_t buf[MAX_PATH * 2] = {};
  const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) return {};
  std::wstring dir(buf, n);
  for (int up = 0; up < 2; ++up) {
    const auto slash = dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos) break;
    dir.resize(slash);
    const std::wstring path = dir + L"\\share\\" + relative;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return path;
  }
  return {};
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

// 系统“字体平滑”开着且类型是 ClearType。
bool SystemClearType() noexcept {
  BOOL smoothing = FALSE;
  UINT type = 0;
  return SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &smoothing, 0) && smoothing &&
         SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE, 0, &type, 0) &&
         type == FE_FONTSMOOTHINGCLEARTYPE;
}

// DPI the candidate window should use at the anchor.

// 候选注释里的标记（◇ ◈ ❖ 等几何图形与装饰符号）。统一用 Segoe UI Symbol，几个标记一样大。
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

// 把内置字体文件做成私有字体集合（需要 Windows 10 1703 起的 IDWriteFactory5）。失败返回 nullptr。
IDWriteFontCollection* LoadBundledFonts(IDWriteFactory* factory) {
  if (factory == nullptr) return nullptr;
  const std::wstring path = FindSharedPath(kBundledFontFile);
  if (path.empty()) return nullptr;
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

bool IsPixelFamily(const std::wstring& family) noexcept {
  for (const PixelFont& f : kPixelFonts) if (family == f.family) return true;
  return false;
}

IDWriteFontCollection* LoadPixelFonts(IDWriteFactory* factory) {
  // 每次弹出候选窗都会新建绘制器，字体留在进程里。工厂是共享的，各线程都能用
  static std::mutex lock;
  static IDWriteFontCollection1* fonts = nullptr;
  if (factory == nullptr) return nullptr;
  std::lock_guard<std::mutex> guard(lock);
  if (fonts == nullptr) {
    IDWriteFactory5* f5 = nullptr;
    if (FAILED(factory->QueryInterface(__uuidof(IDWriteFactory5), reinterpret_cast<void**>(&f5)))) return nullptr;
    IDWriteInMemoryFontFileLoader* loader = nullptr;
    IDWriteFontSetBuilder1* builder = nullptr;
    IDWriteFontSet* set = nullptr;
    if (SUCCEEDED(f5->CreateInMemoryFontFileLoader(&loader)) && SUCCEEDED(f5->RegisterFontFileLoader(loader)) &&
        SUCCEEDED(f5->CreateFontSetBuilder(&builder))) {
      bool any = false;
      for (const PixelFont& f : kPixelFonts) {
        const std::wstring path = FindSharedPath(f.file);
        any = (!path.empty() && AddPacked(f5, loader, builder, path)) || any;
      }
      if (!any || FAILED(builder->CreateFontSet(&set)) || FAILED(f5->CreateFontCollectionFromFontSet(set, &fonts))) fonts = nullptr;
      if (fonts == nullptr) f5->UnregisterFontFileLoader(loader);
    }
    SafeRelease(set);
    SafeRelease(builder);
    SafeRelease(loader);
    SafeRelease(f5);
  }
  if (fonts != nullptr) fonts->AddRef();
  return fonts;
}

}  // namespace suzu::win::tip
