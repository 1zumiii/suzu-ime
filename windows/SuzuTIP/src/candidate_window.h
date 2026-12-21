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

#include "appearance_config.h"
#include "candidate_skin.h"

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
  // dst_pos 非空时由 UpdateLayeredWindow 原子提交位置与尺寸，避免边距变化闪错位（W6）。
  void Render(const POINT* dst_pos = nullptr);
  bool EnsureDib(HDC screen, int full_w, int full_h);
  void ReleaseDib() noexcept;
  void RefreshDarkMode() noexcept;
  // 窗口 = 面板 ∪ 阴影 ∪ 边缘装饰 ∪ 挂件，按 width_、height_ 算出面板四周的边距
  void UpdateCanvas();
  // 有动图或背景滚动且窗口可见时开定时器，否则关掉
  void UpdateAnimationTimer();
  double AnimationElapsed() const noexcept;
  // 动画定时器和异步皮肤解码就绪消息。处理了返回 true，结果写进 result。
  bool HandleSkinMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, LRESULT& result);

  static constexpr UINT_PTR kAnimTimerId = 3;
  static constexpr UINT kMsgSkinReady = WM_APP + 1;
  POINT ComputeWindowPos(const RECT& anchor_rect, int width, int height) const;
  void PlaceAt(const RECT& anchor_rect, int width, int height, bool show);

  HWND hwnd_ = nullptr;
  ID2D1Factory* d2d_ = nullptr;
  IDWriteFactory* dwrite_ = nullptr;
  ID2D1DCRenderTarget* rt_ = nullptr;
  IDWriteTextFormat* format_ = nullptr;
  UINT format_dpi_ = 0;
  float format_font_size_ = 0.0f;
  int format_font_weight_ = 0;
  std::wstring format_family_;
  // 安装目录 share\fonts 里内置的字体（只给候选窗用，不装进系统）。只试加载一次。
  IDWriteFontCollection* bundled_fonts_ = nullptr;
  IDWriteFontCollection* system_fonts_ = nullptr;   // 用内置字体时，表情和标记符号回到系统集合找
  bool bundled_fonts_tried_ = false;
  bool format_bundled_ = false;                     // format_ 用的是内置字体集合
  // 候选参考行高缓存（按字号/字重/缩放/字体变化失效），避免每个候选都多建一次 DirectWrite 排版
  IDWriteTextFormat* ref_format_ = nullptr;
  float ref_scale_ = 0.0f;
  float ref_label_size_ = 0.0f;
  int ref_label_weight_ = 0;
  float ref_font_size_ = 0.0f;
  int ref_font_weight_ = 0;
  float ref_line_height_ = 0.0f;
  float ref_line_baseline_ = 0.0f;
  bool ref_line_valid_ = false;
  // 面板四周留给阴影和装饰的边距（像素）。窗口比面板大，PlaceAt 按面板位置摆放，
  // 多出的区域透明且点击穿透。sys_shadow_ 是系统样式阴影那一圈的宽度。
  int margin_left_ = 0;
  int margin_top_ = 0;
  int margin_right_ = 0;
  int margin_bottom_ = 0;
  int sys_shadow_ = 0;
  float scale_ = 1.0f;
  AppearanceConfig appearance_{};
  FILETIME appearance_mtime_{};
  bool appearance_loaded_ = false;
  ULONGLONG last_appearance_check_ms_ = 0;
  ULONGLONG last_skin_check_ms_ = 0;
  // 个性装饰的图片；动画从 anim_epoch_ms_ 起算
  CandidateSkin skin_;
  ULONGLONG anim_epoch_ms_ = 0;
  bool anim_timer_ = false;
  int last_scroll_px_ = -1;
  size_t last_widget_frame_ = 0;
  // 复用分层窗口的离屏 DIB 与内存 DC（W4），尺寸不变时不重复分配
  HDC dib_dc_ = nullptr;
  HBITMAP dib_bmp_ = nullptr;
  HGDIOBJ dib_old_bmp_ = nullptr;
  int dib_w_ = 0;
  int dib_h_ = 0;
  // 当前显示的是否有候选（挂件只跟着候选出现）
  bool has_rows_ = false;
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
