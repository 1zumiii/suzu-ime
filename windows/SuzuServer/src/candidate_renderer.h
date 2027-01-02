#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwrite.h>
#include <suzu/render/display_list.h>
#include <suzu/win/protocol/messages.h>
#include <suzu/win/protocol/render.h>

#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "appearance_config.h"
#include "candidate_skin.h"
#include <suzu/render/pixel_text.h>

#include <suzu/render/scene_states.h>

struct ID2D1Factory;
struct ID2D1DCRenderTarget;
struct ID2D1SolidColorBrush;
struct IDWriteFactory;
struct IDWriteTextFormat;
struct IDWriteTextLayout;

namespace suzu::win::tip {

namespace pixel = suzu::render::pixel_text;

// One message-only window per active rendering connection.
// 布局、基线对齐、自动换行、高亮块、翻页器与 AI 标识全部由 suzu::render::RenderSession
// 输出 DisplayList，本类仅作为 Direct2D / DirectWrite 薄绘制后端。
class CandidateRenderer {
 public:
  // prefs 是设置程序写的 state\input_prefs.json，候选窗大小从这里读；为空时总是 100%
  CandidateRenderer(const std::wstring& dir, const std::shared_ptr<CandidateSkin::Cache>& cache,
                    const std::wstring& prefs = {})
      : user_dir_(dir), prefs_path_(prefs), shared_(cache), skin_(cache), anim_epoch_(cache->epoch) {}
  void Preload() {
    ReloadAppearanceIfNeeded();
    RefreshDarkMode();
    SyncScene(user_dir_);
  }
  bool Visible() const { return visible_; }
  bool MayAnimate() const {
    return appearance_.decorations_enabled || LiveBackdrop() || settling_ || (toast_mode_ && toast_voice_);
  }
  ~CandidateRenderer();

  CandidateRenderer(const CandidateRenderer&) = delete;
  CandidateRenderer& operator=(const CandidateRenderer&) = delete;

  bool Draw(render::Surface& surface, uint32_t request, render::Request options,
            const protocol::SnapshotResponse& snapshot);

  struct PreviewOutput {
    int full_w = 0;
    int full_h = 0;
    int panel_x = 0;
    int panel_y = 0;
    int panel_w = 0;
    int panel_h = 0;
    bool animated = false;      // 底板持续变化，或换选动画还没到位，需要按帧重画
    bool scene_failed = false;  // 选了场景主题但读不出来
    bool clipped = false;       // 四周的光影放不下，裁掉了外圈
    float pager_gap = 0.0f;     // 两个箭头看得见的边之间的距离，96 DPI 像素
    render::Reach reach{};      // 模型等伸到候选框外多远
    std::vector<suzu::render::HitRegion> regions;  // 可点选的元素，整张图的物理像素
    std::vector<suzu::render::ScenePart> scene_parts;  // 场景里的部件，坐标同上
    std::vector<uint8_t> pbgra;
  };

  // 之后的预览画动画的第 seconds 秒，不看实际时间，也不管系统有没有关动画。小于 0 恢复按实际时间画。
  // restart 时忘掉上一帧的选中位置，不接着做换选动画。
  void SetPreviewTime(double seconds, bool restart);
  // 编辑主题时用，对之后的预览起作用。见 SceneReactions::Play 和 Hold
  void PlayPreview(int event) { preview_play_ = event; }
  void HoldPreview(int kind, int index, int state) { preview_hold_ = {kind, index, state}; }
  // 图的四周多留一些，拖动部件时大小不常变，不必整张重画
  void SetPreviewRoomy(bool on) { preview_roomy_ = on; }

  // 设置页实时预览同源离屏渲染：直接复用同一套 DisplayList + Direct2D/DirectWrite + CandidateSkin。
  bool RenderPreview(const AppearanceConfig& ap,
                     const std::wstring& skin_user_dir,
                     UINT dpi,
                     bool system_dark,
                     const protocol::SnapshotResponse& snapshot,
                     PreviewOutput& out);

  static LRESULT CALLBACK WndProc(HWND hwnd,
                                  UINT msg,
                                  WPARAM wparam,
                                  LPARAM lparam);

 private:
  struct CachedLayout {
    std::string utf8;
    suzu::render::TextRole role = suzu::render::TextRole::kCandidate;
    float font_size_px = 0.0f;
    int font_weight = 400;
    IDWriteTextLayout* layout = nullptr;
    std::vector<DWRITE_TEXT_RANGE> dim_ranges;
  };

  void Update(const protocol::SnapshotResponse& snapshot);
  void ShowToast(uint32_t kind);  // 见 render::Request::toast
  // 听写提示里的图标和声波，名字由提示自己写。实现在 candidate_renderer_voice.cpp
  void DrawVoice(ID2D1SolidColorBrush* brush, float lift);
  void Destroy();
  bool EnsureCreated();
  bool EnsureTextFormat(UINT dpi);
  void ReloadAppearanceIfNeeded();
  void ReloadWindowScale();
  void ReleaseTextCache();

  // 场景主题：底板、选中框、描边和阴影由 core/render 的场景渲染画成位图垫在最下面，
  // 文字、边缘装饰和挂件仍由本类画。
  void SyncScene(const std::wstring& user_dir);
  // 当前配色（含内置深浅色）的底板色和选中色
  void CurrentBackgrounds(suzu::render::Rgba& panel, suzu::render::Rgba& selected) const;
  void ApplyScene(suzu::render::Appearance& ap) const;
  void ApplySceneColors(suzu::render::Palette& palette) const;
  // 箭头按行高居中时字号越大越往下沉，抬回到与序号字号时一样高
  void LiftPager(suzu::render::Appearance& ap);
  // 单独设了箭头间距时，从看得见的边量起，格子可以交叠
  void SpacePager(suzu::render::Appearance& ap);
  float pager_gap_ = 0.0f;
  void ApplyPreviewRequests(const suzu::render::DisplayList& dl);
  bool SceneUsesOwnColors() const {
    return !(appearance_.scene_custom_colors && appearance_.theme == ThemeMode::kCustom);
  }
  const suzu::render::DisplayList& ActiveList() const {
    return toast_mode_ ? toast_list_ : render_session_.CurrentList();
  }
  bool DrawScene(double elapsed);
  // 文字画成什么样：照现在的状态，或者候选全按没选中、全按选中
  enum class Look { kShown, kDry, kWet };
  // 场景接管文字时，把文字交给它画：没选中、选中两种颜色各一份。否则清掉上次交的
  void HandInk(int full_w, int full_h);
  suzu::render::Rgba TextColor(const suzu::render::DrawCommand& cmd, Look look) const;
  bool OwnDisabledPager(const suzu::render::DrawCommand& cmd) const;
  // 这条指令画的是哪种文字、哪个状态；没有样式可用的返回 false
  bool TextKind(const suzu::render::DrawCommand& cmd, Look look, GlowText& which, bool& active) const;
  // 与直接写字不同的样式，没有时为空
  const TextStyle* StyleOf(const suzu::render::DrawCommand& cmd, Look look) const;
  suzu::render::TextImage FillImageOf(const std::string& name);
  // 候选框四角，像素
  suzu::render::Corners PanelCorners() const;
  // 有样式的文字：投影、发光、描边，和要自己画的字（StyleOf()->Replaces()），与整个窗口一样大的预乘 BGRA；没有时为空。
  // 借候选窗的位图画，要在 BeginDraw 之前调用
  std::vector<uint8_t> MakeStyled(Look look, int full_w, int full_h);
  void DrawStyled(const std::vector<uint8_t>& pixels, int full_w, int full_h);
  // 文字指令的原点到候选框左上角；场景抬起选中框时，里面的文字一起上移
  float TextTop(const suzu::render::DrawCommand& cmd) const;
  void DrawTextCommand(const suzu::render::DrawCommand& cmd, float ox, float oy, suzu::render::Rgba color,
                       ID2D1SolidColorBrush* brush);
  // 底板自己在动
  bool LiveBackdrop() const { return !toast_mode_ && scene_ != nullptr && scene_->Animated() && !reduced_motion_; }

  // DirectWrite 测量回调：同步建立并缓存 IDWriteTextLayout，供 Render() 直接复用来画。
  suzu::render::TextMetrics MeasureText(std::string_view utf8,
                                        suzu::render::TextRole role,
                                        float font_size_px,
                                        int font_weight);
  const CachedLayout* FindOrCreateLayout(std::string_view utf8,
                                         suzu::render::TextRole role,
                                         float font_size_px,
                                         int font_weight);
  IDWriteTextLayout* BuildDWriteLayout(const std::wstring& wide,
                                       suzu::render::TextRole role,
                                       float font_size_px,
                                       int font_weight,
                                       suzu::render::TextMetrics& out_metrics,
                                       float shrink = 1.0f);  // 字号已经除过它，字间距照着除
  void EnsureRefLineMetrics();
  float MarkerStroke(float side) const noexcept;
  void DrawMarker(ID2D1RenderTarget* rt, const suzu::render::DrawCommand& cmd, float ox, float oy,
                  ID2D1SolidColorBrush* brush);

  // 像素化文字，见 candidate_renderer_pixel.cpp。不用像素化、或一格不到一个像素时返回 false，照原样画
  struct PixelBlock {
    suzu::render::DrawOpKind kind{};
    suzu::render::MarkerKind marker{};
    suzu::render::TextRole role{};
    int weight = 0;
    float size = 0.0f, width = 0.0f;
    suzu::render::Rgba color{};
    std::string text;
    bool drawn = false;
    int x = 0, y = 0;  // 图的左上角相对指令的左上角，像素
    pixel::Block image;
  };
  bool DrawBlocks(const suzu::render::DrawCommand& cmd, float ox, float oy, suzu::render::Rgba color);
  bool MakeBlocks(const suzu::render::DrawCommand& cmd, suzu::render::Rgba color, PixelBlock& out);
  bool EnsurePixelTarget(int w, int h);
  void ReleasePixelTarget() noexcept;
  const std::wstring& FamilyOf(suzu::render::TextRole role) const;
  float GridOf(suzu::render::TextRole role);  // 像素字体自己的格数，别的字体为 0
  // 随程序带的字体所在的集合，系统字体返回空
  IDWriteFontCollection* BundledFor(const std::wstring& family);

  // 输出预乘 BGRA 到共享区，保留圆角与阴影的透明度。
  void Render();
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

  const std::wstring user_dir_;
  const std::wstring prefs_path_;
  render::Surface* surface_ = nullptr;
  uint32_t request_ = 0;
  UINT dpi_ = 96;
  UINT work_width_ = 0;
  bool published_ = false;
  bool visible_ = false;
  void* bits_ = nullptr;
  HWND hwnd_ = nullptr;
  ID2D1Factory* d2d_ = nullptr;
  IDWriteFactory* dwrite_ = nullptr;
  ID2D1DCRenderTarget* rt_ = nullptr;
  IDWriteTextFormat* format_ = nullptr;
  UINT format_dpi_ = 0;
  float format_zoom_ = 0.0f;
  float format_font_size_ = 0.0f;
  int format_font_weight_ = 0;
  std::wstring format_family_;
  // 安装目录 share\fonts 里内置的字体（只给候选窗用，不装进系统）。只试加载一次，像素字体用到才加载。
  IDWriteFontCollection* bundled_fonts_ = nullptr;
  IDWriteFontCollection* system_fonts_ = nullptr;   // 用内置字体时，表情和标记符号回到系统集合找
  IDWriteFontCollection* pixel_fonts_ = nullptr;
  bool bundled_fonts_tried_ = false;
  bool pixel_fonts_tried_ = false;
  IDWriteFontCollection* format_fonts_ = nullptr;   // format_ 用的内置集合，系统字体为空；不计引用
  // 候选参考行高缓存（按字号/字重/缩放/字体变化失效），防止 Emoji 把单行撑高
  IDWriteTextFormat* ref_format_ = nullptr;
  float ref_scale_ = 0.0f;
  float ref_font_size_ = 0.0f;
  int ref_font_weight_ = 0;
  float ref_line_height_ = 0.0f;
  float ref_line_baseline_ = 0.0f;
  bool ref_line_valid_ = false;
  // 面板四周留给阴影和装饰的边距（像素）。
  bool canvas_clipped_ = false;
  int margin_left_ = 0;
  int margin_top_ = 0;
  int margin_right_ = 0;
  int margin_bottom_ = 0;
  int sys_shadow_ = 0;
  render::Reach reach_{};
  float scale_ = 1.0f;         // 屏幕缩放乘 zoom_
  float zoom_ = 1.0f;          // 这台电脑上候选窗显示成原本大小的多少倍，预览总是 1
  FILETIME prefs_mtime_{};
  AppearanceConfig appearance_{};
  FILETIME appearance_mtime_{};
  bool appearance_loaded_ = false;
  ULONGLONG last_appearance_check_ms_ = 0;
  ULONGLONG last_skin_check_ms_ = 0;
  const std::shared_ptr<CandidateSkin::Cache> shared_;
  std::shared_ptr<const suzu::render::SceneTheme> scene_;         // 已按用户的调整改过
  std::shared_ptr<const suzu::render::SceneTheme> scene_source_;  // 主题文件原样
  std::string scene_id_;
  suzu::render::SceneAdjust scene_adjust_;
  std::unique_ptr<SceneCanvas> scene_canvas_;
  suzu::render::Palette palette_{};  // 当前候选的配色，已并入场景的
  bool text_dirty_ = true;  // 文字或排版变了，光和交给场景的文字要重做
  std::vector<uint8_t> styled_;
  std::map<std::string, FillImage> fill_images_;
  std::wstring preview_dir_;   // 画预览时图片从这里读，平时为空
  bool ink_ = false;        // 文字由场景画
  bool settling_ = false;   // 换选动画还没到位
  bool reduced_motion_ = false;  // 只显示静止画面，预览不受影响
  bool scene_failed_ = false;
  suzu::render::DisplayList toast_list_;  // 场景主题下的中/英提示：只有一块面板
  // 个性装饰的图片；动画从 anim_epoch_ 起算
  CandidateSkin skin_;
  std::chrono::steady_clock::time_point anim_epoch_;
  double preview_time_ = -1.0;  // 不小于 0 时代替实际时间
  bool preview_restart_ = false;
  int preview_play_ = -1;
  bool preview_roomy_ = false;
  suzu::render::SceneStates::Hold preview_hold_{};
  bool anim_timer_ = false;
  UINT anim_ms_ = 0;        // 定时器正按场景动画的这个固定间隔走，0 为没有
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
  // 共享渲染核心会话（复用 DisplayList 内存池）
  suzu::render::RenderSession render_session_;
  std::vector<CachedLayout> text_cache_;
  // 画像素字的小画布，和这次排版里画过的
  ID2D1DCRenderTarget* pixel_rt_ = nullptr;
  HDC pixel_dc_ = nullptr;
  HBITMAP pixel_bmp_ = nullptr;
  HGDIOBJ pixel_old_ = nullptr;
  void* pixel_bits_ = nullptr;
  int pixel_w_ = 0;
  int pixel_h_ = 0;
  std::vector<PixelBlock> pixel_blocks_;
  // 中/英切换轻量提示框
  IDWriteTextLayout* toast_layout_ = nullptr;
  float toast_x_ = 0.0f;
  float toast_y_ = 0.0f;
  bool toast_chinese_ = true;
  int width_ = 0;
  int height_ = 0;
  // 深色模式，在 Update/ShowModeToast 时读一次注册表，Render 直接用。
  bool dark_ = false;
  bool toast_mode_ = false;
  bool toast_voice_ = false;
};

}  // namespace suzu::win::tip
