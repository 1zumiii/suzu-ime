#pragma once

#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>

#include <cstdint>
#include <string>
#include <vector>

namespace suzu::win::tip {

// 一个候选最多显示的 UTF-16 码元数；整句候选很长时截断，不把窗口撑出屏幕。
constexpr size_t kMaxCandidateUnits = 28;
constexpr size_t kMaxPreeditUnits = 48;

template <typename T>
void SafeRelease(T*& p) noexcept {
  if (p != nullptr) {
    p->Release();
    p = nullptr;
  }
}

std::wstring Ellipsize(const std::wstring& text, size_t max_units, bool keep_tail);
bool IsSystemDarkMode() noexcept;
std::wstring BuildAiBadgeText(int32_t ai_state);
bool SystemClearType() noexcept;
bool IsMarkerSymbol(wchar_t ch) noexcept;
std::vector<DWRITE_TEXT_RANGE> FindDimMarkers(const std::wstring& text);
void ApplyEmojiFont(IDWriteTextLayout* layout, const std::wstring& text,
                    IDWriteFontCollection* sys);

D2D1_COLOR_F Rgb(BYTE r, BYTE g, BYTE b) noexcept;
D2D1_COLOR_F Hex(uint32_t rgba) noexcept;
D2D1_COLOR_F Mix(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) noexcept;
float Luma(const D2D1_COLOR_F& c) noexcept;

// 候选框各部分的颜色。内置的浅色、深色保持原来的样子（序号与候选字同色）；
// 自定义配色与 Mac 一致，序号、注释与 ◇ 标志各用各的颜色。
struct Palette {
  D2D1_COLOR_F bg, border, preedit, hl_bg, hl_fg, text, label, comment, badge,
      marker;
};

Palette BuiltinPalette(bool dark) noexcept;
// 安装目录 share 下的文件或目录，不存在时返回空串。服务在安装根目录，设置程序在 settings 子目录。
std::wstring FindSharedPath(const wchar_t* relative);
IDWriteFontCollection* LoadBundledFonts(IDWriteFactory* factory);
// 随程序带的像素字体 Fusion Pixel（OFL 许可），10 格和 12 格各一款。整个进程只解包一次，调用方释放
bool IsPixelFamily(const std::wstring& family) noexcept;
IDWriteFontCollection* LoadPixelFonts(IDWriteFactory* factory);

}  // namespace suzu::win::tip
