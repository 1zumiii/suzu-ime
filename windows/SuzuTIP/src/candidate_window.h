#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwrite.h>

#include <string>
#include <vector>

#include <suzu/win/protocol/messages.h>

struct ID2D1Factory;
struct ID2D1DCRenderTarget;
struct ID2D1SolidColorBrush;
struct IDWriteFactory;
struct IDWriteTextFormat;
struct IDWriteTextLayout;

namespace suzu::win::tip {

// Non-activating topmost popup window for desktop candidate display.
// Text is drawn with Direct2D/DirectWrite so color fonts (emoji) render in
// color; sizes follow the DPI of the monitor the anchor is on.
class CandidateWindow {
 public:
  CandidateWindow() = default;
  ~CandidateWindow();

  CandidateWindow(const CandidateWindow&) = delete;
  CandidateWindow& operator=(const CandidateWindow&) = delete;

  // has_anchor=false: the host has no caret position yet (e.g. Chromium
  // before layout). A hidden window then waits for Reposition() instead of
  // appearing at a made-up spot; a visible window stays where it is.
  void Update(const protocol::SnapshotResponse& snapshot,
              const RECT& anchor_rect,
              bool has_anchor = true);
  void ShowModeToast(bool ascii_mode,
                     const RECT& anchor_rect,
                     bool has_anchor = true);
  void Reposition(const RECT& anchor_rect);
  void Hide();
  void Destroy();

  static void SetModuleInstance(HINSTANCE instance) noexcept;
  static void UnregisterWindowClass() noexcept;

  static LRESULT CALLBACK WndProc(HWND hwnd,
                                  UINT msg,
                                  WPARAM wparam,
                                  LPARAM lparam);

 private:
  enum class Role { kPreedit, kBadge, kCandidate, kComment, kToast, kMarker, kPager };
  // AI 标记，自己画成图形，与 Mac（BadgeGlyph）和 Android（ComboBadgeSpan）一致：
  //   kHollow ◇ 模型参与排序；kPetals ❖ 语法模型整句；kCombo ❖◇ 两者都参与，
  //   画成 ◇ 里套一个 ❖，只占一个位置；kNested ◈ 两阶段拼出的首选。
  enum class Marker { kHollow, kPetals, kCombo, kNested };
  enum class ThemeMode { kSystem, kLight, kDark, kCustom };
  // suzu_appearance.json 的内容。尺寸单位是 96 DPI 下的像素，取值范围与服务端校验一致。
  // 各项含义与 Mac 的 AppearanceSettings 相同：item_padding_x 是候选左右留白之和，
  // corner_radius 同时用于面板和高亮块。
  struct AppearanceConfig {
    bool vertical = false;
    float font_size = 16.0f;
    bool show_comment = true;
    ThemeMode theme = ThemeMode::kSystem;
    std::wstring font_family;   // 空：微软雅黑 UI
    float label_font_size = 16.0f;
    bool bold_highlight = false;
    float corner_radius = 6.0f;
    float item_height = 24.0f;
    float item_padding_x = 8.0f;
    float item_spacing = 6.0f;
    float panel_padding_x = 8.0f;
    float panel_padding_y = 7.0f;
    bool show_pagination = true;
    // theme 为 kCustom 时使用的颜色（0xRRGGBB）
    uint32_t panel_bg = 0xFCFCFD;
    uint32_t highlight_bg = 0xE0EEFF;
    uint32_t text = 0x1F2937;
    uint32_t highlight_text = 0x0F4C9C;
    uint32_t label = 0x1F2937;
    uint32_t comment = 0x6B7280;
  };
  struct Run {
    IDWriteTextLayout* layout = nullptr;
    float x = 0;
    float y = 0;
    Role role = Role::kCandidate;
    bool selected = false;
    // 注释里的“暗标记”（标记后跟 U+FE0E），画成半透明，与 Android 一致。
    std::vector<DWRITE_TEXT_RANGE> dim_ranges;
    // Role::kCandidate：开头序号（含“. ”）的长度，序号用自己的字号和颜色。
    UINT32 label_len = 0;
    // Role::kMarker：(x, y) 是标记正方形的左上角，side 是边长。
    Marker marker = Marker::kHollow;
    // kMarker：暗标记；kPager：这个方向没有可翻的页。
    bool dim = false;
    float side = 0;
  };

  bool EnsureCreated();
  bool EnsureTextFormat(UINT dpi);
  void ReloadAppearanceIfNeeded();
  void ReleaseRuns();
  IDWriteTextLayout* MakeLayout(const std::wstring& text,
                                float& width,
                                float& height);
  // 候选：序号（label_len 个码元）用序号字号，选中且开了加粗时候选字加粗。
  IDWriteTextLayout* MakeCandidateLayout(const std::wstring& label,
                                         const std::wstring& text,
                                         bool selected,
                                         float& width,
                                         float& height);
  // 注释用的排版：字号是候选字的 kCommentScale 倍（与 Mac 注释用小一号的标签字体一致），
  // baseline_dy 返回与同一行候选字基线对齐要下移的距离。
  IDWriteTextLayout* MakeCommentLayout(const std::wstring& text,
                                       IDWriteTextLayout* main_layout,
                                       float& width,
                                       float& height,
                                       float& baseline_dy);
  // 注释全是 AI 标记时按图形排版，返回占用的宽度；不是标记时返回 -1，按文字排版。
  float AddMarkerRuns(const std::wstring& comment, float x, float y,
                      float line_h, bool selected);
  void DrawMarker(const Run& r, ID2D1SolidColorBrush* brush);
  // 把当前内容画进分层窗口（每像素透明度：圆角与阴影）。尺寸取 width_、height_。
  void Render();
  void RefreshDarkMode() noexcept;
  void PlaceAt(const RECT& anchor_rect, int width, int height, bool show);

  HWND hwnd_ = nullptr;
  ID2D1Factory* d2d_ = nullptr;
  IDWriteFactory* dwrite_ = nullptr;
  ID2D1DCRenderTarget* rt_ = nullptr;
  IDWriteTextFormat* format_ = nullptr;
  UINT format_dpi_ = 0;
  float format_font_size_ = 0.0f;
  std::wstring format_family_;
  // 面板四周留给阴影的边距（像素）。窗口比面板大一圈，PlaceAt 按面板位置摆放。
  int margin_ = 0;
  float scale_ = 1.0f;
  AppearanceConfig appearance_{};
  FILETIME appearance_mtime_{};
  bool appearance_loaded_ = false;
  ULONGLONG last_appearance_check_ms_ = 0;
  std::vector<Run> runs_;
  // Highlight rectangle of the selected candidate, in pixels.
  float hl_left_ = 0, hl_top_ = 0, hl_right_ = 0, hl_bottom_ = 0;
  bool has_highlight_ = false;
  int width_ = 0;
  int height_ = 0;
  bool pending_show_ = false;
  // 最近一次宿主给出的光标位置。没有新位置时用它，不从窗口位置倒推。
  RECT last_anchor_{};
  bool has_last_anchor_ = false;
  // 深色模式，在 Update/ShowModeToast 时读一次注册表，Render 直接用。
  bool dark_ = false;
  bool toast_mode_ = false;
};

}  // namespace suzu::win::tip
