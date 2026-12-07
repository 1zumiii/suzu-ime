#include "glyph_scan.h"

#include <windows.h>
#include <dwrite_2.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace suzu::win::server {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kFileName[] = L"glyph_missing.txt";
constexpr wchar_t kBaseFamily[] = L"Microsoft YaHei UI";

struct Range {
  UINT32 lo;
  UINT32 hi;
};
constexpr Range kRanges[] = {
    {0x2600, 0x27BF},   {0x2B00, 0x2BFF},    // 杂项符号、装饰符号、箭头补充
    {0x3400, 0x4DBF},   {0x4E00, 0x9FFF},    // 扩展 A、基本区
    {0xF900, 0xFAFF},                        // 兼容汉字
    {0x1F000, 0x1FAFF},                      // 表情与符号
    {0x20000, 0x323AF},                      // 扩展 B 到 H、I，兼容汉字补充
};

// 只含一个字符（一个码位，可能是代理对）的文本，给 IDWriteFontFallback::MapCharacters 用。
// 对象在栈上，引用计数不起作用。
class OneCharSource final : public IDWriteTextAnalysisSource {
 public:
  explicit OneCharSource(UINT32 cp) {
    if (cp >= 0x10000) {
      cp -= 0x10000;
      text_[0] = static_cast<wchar_t>(0xD800 + (cp >> 10));
      text_[1] = static_cast<wchar_t>(0xDC00 + (cp & 0x3FF));
      len_ = 2;
    } else {
      text_[0] = static_cast<wchar_t>(cp);
      len_ = 1;
    }
  }
  UINT32 length() const { return len_; }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteTextAnalysisSource)) {
      *out = static_cast<IDWriteTextAnalysisSource*>(this);
      return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
  ULONG STDMETHODCALLTYPE Release() override { return 1; }

  HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 pos, const WCHAR** text,
                                              UINT32* len) override {
    if (pos < len_) {
      *text = text_ + pos;
      *len = len_ - pos;
    } else {
      *text = nullptr;
      *len = 0;
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 pos, const WCHAR** text,
                                                  UINT32* len) override {
    if (pos > 0 && pos <= len_) {
      *text = text_;
      *len = pos;
    } else {
      *text = nullptr;
      *len = 0;
    }
    return S_OK;
  }
  DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() override {
    return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
  }
  HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32 pos, UINT32* len,
                                          const WCHAR** locale) override {
    *locale = L"zh-CN";
    *len = pos < len_ ? len_ - pos : 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetNumberSubstitution(
      UINT32 pos, UINT32* len, IDWriteNumberSubstitution** sub) override {
    *sub = nullptr;
    *len = pos < len_ ? len_ - pos : 0;
    return S_OK;
  }

 private:
  wchar_t text_[2]{};
  UINT32 len_ = 0;
};

bool Drawable(IDWriteFontFallback* fallback, IDWriteFontCollection* fonts, UINT32 cp) {
  OneCharSource src(cp);
  UINT32 mapped_len = 0;
  ComPtr<IDWriteFont> font;
  FLOAT scale = 1.0f;
  if (FAILED(fallback->MapCharacters(&src, 0, src.length(), fonts, kBaseFamily,
                                     DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                     DWRITE_FONT_STRETCH_NORMAL, &mapped_len, &font, &scale)) ||
      !font) {
    return false;
  }
  BOOL exists = FALSE;
  return SUCCEEDED(font->HasCharacter(cp, &exists)) && exists;
}

std::wstring OsVersion() {
  using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
  OSVERSIONINFOW vi{};
  vi.dwOSVersionInfoSize = sizeof(vi);
  if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
    if (auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"))) {
      fn(&vi);
    }
  }
  return std::to_wstring(vi.dwMajorVersion) + L"." + std::to_wstring(vi.dwMinorVersion) + L"." +
         std::to_wstring(vi.dwBuildNumber);
}

std::string Utf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0,
                                    nullptr, nullptr);
  std::string s(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr,
                      nullptr);
  return s;
}

std::string Hex(UINT32 v) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%X", v);
  return buf;
}

void Scan(const std::filesystem::path& path, const std::string& tag) {
  SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
  const auto t0 = std::chrono::steady_clock::now();
  ComPtr<IDWriteFactory2> factory;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2),
                                 reinterpret_cast<IUnknown**>(factory.GetAddressOf())))) {
    return;
  }
  ComPtr<IDWriteFontFallback> fallback;
  ComPtr<IDWriteFontCollection> fonts;
  if (FAILED(factory->GetSystemFontFallback(&fallback)) ||
      FAILED(factory->GetSystemFontCollection(&fonts))) {
    return;
  }

  std::vector<std::string> lines;
  size_t total = 0;
  for (const Range& r : kRanges) {
    bool in_run = false;
    UINT32 start = 0;
    for (UINT32 cp = r.lo;; cp++) {
      const bool miss = !Drawable(fallback.Get(), fonts.Get(), cp);
      if (miss) {
        total++;
        if (!in_run) {
          in_run = true;
          start = cp;
        }
      }
      if (in_run && (!miss || cp == r.hi)) {
        const UINT32 end = miss ? cp : cp - 1;
        lines.push_back(start == end ? Hex(start) : Hex(start) + "-" + Hex(end));
        in_run = false;
      }
      if (cp == r.hi) break;
    }
  }

  char when[32];
  const std::time_t now = std::time(nullptr);
  std::tm tm{};
  gmtime_s(&tm, &now);
  std::strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", &tm);
  std::string body = "# 本机字体画不出的字（" + tag + when + "），由 Suzu 生成\n";
  for (const std::string& l : lines) body += l + "\n";

  std::filesystem::path tmp = path;
  tmp += L".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return;
    out.write(body.data(), static_cast<std::streamsize>(body.size()));
    if (!out) return;
  }
  if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    DeleteFileW(tmp.c_str());
    return;
  }
  const double sec =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::fprintf(stderr, "[suzu_server] stage=glyph_scan missing=%zu ranges=%zu seconds=%.1f\n",
               total, lines.size(), sec);
  std::fflush(stderr);
}

}  // namespace

void StartGlyphScanIfNeeded(const std::wstring& user_dir) {
  if (user_dir.empty()) return;
  const std::filesystem::path path = std::filesystem::path(user_dir) / kFileName;

  // 标记：系统版本与系统字体族数。装了新字体或系统升级后重扫
  UINT32 families = 0;
  {
    ComPtr<IDWriteFactory> factory;
    ComPtr<IDWriteFontCollection> fonts;
    if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                      reinterpret_cast<IUnknown**>(factory.GetAddressOf()))) &&
        SUCCEEDED(factory->GetSystemFontCollection(&fonts))) {
      families = fonts->GetFontFamilyCount();
    }
  }
  const std::string tag =
      "Windows " + Utf8(OsVersion()) + "，字体 " + std::to_string(families) + " 族，";

  {
    std::ifstream in(path, std::ios::binary);
    if (in) {
      std::string head(400, '\0');
      in.read(head.data(), static_cast<std::streamsize>(head.size()));
      head.resize(static_cast<size_t>(in.gcount()));
      if (head.find(tag) != std::string::npos) return;
    }
  }
  std::thread([path, tag]() { Scan(path, tag); }).detach();
}

}  // namespace suzu::win::server
