#pragma once

// 候选框的个性装饰（背景图、边缘装饰、挂件）和自定义阴影、描边的绘制。
// 绘制目标是分层窗口上的 DC 绘制目标，用不了 D2D 特效：阴影在内存里模糊后贴图。

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d2d1.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "appearance_config.h"
#include "skin_geometry.h"
#include "scene_library.h"

namespace suzu::win::tip {

class CandidateSkin {
 public:
  struct Cache;
  explicit CandidateSkin(std::shared_ptr<Cache> cache = {});
  ~CandidateSkin();

  CandidateSkin(const CandidateSkin&) = delete;
  CandidateSkin& operator=(const CandidateSkin&) = delete;

  // 检查 user_dir\skins 下的图片路径与修改时间；装饰关闭时立刻放掉全部图片。
  // 需要解码的图片交给线程池异步解码，完成后向 notify_hwnd 投递 notify_msg（解码期间按无装饰画）。
  // 返回 true 表示当前已有同步变化（如关闭装饰、清空图片或整图切线变化）。
  bool BeginSync(const AppearanceConfig& cfg, const std::wstring& user_dir,
                 HWND notify_hwnd, UINT notify_msg, bool synchronous = false);
  // 在窗口线程收到 notify_msg 后调用：把后台解码结果换入当前槽位。返回 true 表示画面有变化。
  bool ApplyAsyncResults(const AppearanceConfig& cfg);
  // 窗口销毁前调用：作废在途的后台解码（不再向已销毁的窗口投递消息），并撤掉在途槽位的解码中标记。
  // 本对象随输入法实例复用（Deactivate 后可能再 Activate），之后的 BeginSync 换用新状态重新解码。
  void CancelAsync() noexcept;

  // 绘制目标要释放或重建前调用：放掉与它绑定的位图，解码结果保留
  void ReleaseDeviceResources() noexcept;

  bool HasBackground() const noexcept { return !background_.frames.empty(); }
  bool HasWidget() const noexcept { return !widget_.frames.empty(); }
  bool HasFrame() const noexcept;
  // 背景按高度裁切且开了自动滚动
  bool BackgroundScrolls(const AppearanceConfig& cfg) const noexcept;

  // 边缘装饰占的范围（候选框左上角为原点，设备像素），没有装饰时就是候选框本身
  skin::RectF FrameCanvas(const AppearanceConfig& cfg, float box_w, float box_h,
                          float scale) const;
  // 挂件的位置（取整到像素）；没有挂件时返回 false
  bool WidgetRect(const AppearanceConfig& cfg, float box_w, float scale,
                  skin::RectF& out) const;

  // 背景图和蒙版。调用方已把绘制范围裁成候选框的圆角矩形。
  void DrawBackground(ID2D1RenderTarget* rt, const AppearanceConfig& cfg, float box_w,
                      float box_h, double elapsed_s, float scale);
  void DrawFrame(ID2D1RenderTarget* rt, const AppearanceConfig& cfg, float box_w, float box_h,
                 float scale);
  void DrawWidget(ID2D1RenderTarget* rt, const AppearanceConfig& cfg, const skin::RectF& rect,
                  double elapsed_s);
  // 模糊阴影：shape 是投下阴影的圆角矩形（已含 spread，取整到像素），corners 是它的圆角，
  // sigma 是模糊程度，(dx, dy) 是偏移。slot 0 给面板、1 给选中候选，各缓存一份。
  void DrawShadow(ID2D1RenderTarget* rt, int slot, const skin::RectF& shape,
                  const suzu::render::Corners& corners, float sigma, uint32_t color, float dx, float dy);

  // 离下一次需要重画还有多少毫秒；0 表示没有动画
  UINT NextFrameDelayMs(const AppearanceConfig& cfg, bool widget_shown, double elapsed_s,
                        float scale) const;
  // 当前背景滚动的取整像素偏移（未滚动时为 -1）与挂件当前帧号，用于动画定时器跳过无变化帧
  int ScrollPixelOffset(const AppearanceConfig& cfg, float box_w, float box_h, double elapsed_s,
                        float scale) const;
  size_t WidgetFrameIndex(double elapsed_s) const;

 private:
  enum class SlotKind { kBackground, kWidget, kFrameSource, kPiece };

  // 只共享只读像素，D2D 位图、缩放结果和解码通知仍归各自的连接。
  using Pixels = std::shared_ptr<const std::vector<uint8_t>>;
  struct Image {
    std::wstring path;
    FILETIME mtime{};
    std::wstring pending_path;
    FILETIME pending_mtime{};
    bool loading = false;
    uint64_t gen = 0;
    int w = 0;
    int h = 0;
    std::vector<Pixels> frames;   // BGRA，预乘透明度
    std::vector<double> delays;
    ID2D1Bitmap* bitmap = nullptr;
    size_t bitmap_frame = 0;
  };
  struct ScaledBgCache {
    int dst_w = 0;
    int dst_h = 0;
    std::vector<uint8_t> pbgra;
    ID2D1Bitmap* bitmap = nullptr;
  };
  // 挂件预缩缓存：按挂件 gen 和目标尺寸作废，动图逐帧按需缩放
  struct ScaledWidgetCache {
    uint64_t gen = ~uint64_t{0};
    int dst_w = 0;
    int dst_h = 0;
    std::vector<std::vector<uint8_t>> frames;
    ID2D1Bitmap* bitmap = nullptr;
    size_t bitmap_frame = 0;
  };
  struct ShadowCache {
    int mask_w = 0;
    int mask_h = 0;
    int shape_w = -1;
    int shape_h = -1;
    suzu::render::Corners corners = suzu::render::EvenCorners(-1.0f);
    float sigma = -1.0f;
    uint32_t color = 0;
    int pad = 0;
    std::vector<uint8_t> bgra;
    ID2D1Bitmap* bitmap = nullptr;
  };
  struct CompletedSlot {
    SlotKind kind = SlotKind::kBackground;
    int piece_index = 0;
    uint64_t gen = 0;
    std::wstring path;
    FILETIME mtime{};
    int w = 0;
    int h = 0;
    std::vector<Pixels> frames;
    std::vector<double> delays;
  };
  struct Entry {
    std::wstring path;
    FILETIME mtime{};
    std::mutex decode;
    std::atomic<bool> ready{false};
    CompletedSlot result;  // ready 发布后只读
  };

 public:
  // 每个用途只保留最新的一个版本。跨连接只共享皮肤，不缓存输入或候选。
  struct Cache {
    std::mutex mu;
    std::array<std::shared_ptr<Entry>, 3 + kFramePieceCount> entries{};
    // 不用 GetTickCount64：它 15.6 ms 才走一格，紧跟着上一帧的换选会算成没过时间，动画被跳过
    const std::chrono::steady_clock::time_point epoch = std::chrono::steady_clock::now();
    SceneLibrary scenes;
  };

 private:
  std::shared_ptr<Cache> cache_;
  struct AsyncState {
    std::mutex mu;
    bool alive = true;
    std::vector<CompletedSlot> completed;
  };

  static void Reset(Image& img) noexcept;
  static void DropPending(Image& img) noexcept;
  void DropAllPending() noexcept;
  void StopAsync() noexcept;
  void ClearScaledBg() noexcept;
  void EnsureOwner(ID2D1RenderTarget* rt) noexcept;
  ID2D1Bitmap* BitmapFor(ID2D1RenderTarget* rt, Image& img, size_t frame);
  ID2D1Bitmap* ScaledBackgroundBitmap(ID2D1RenderTarget* rt, int dst_w, int dst_h);
  ID2D1Bitmap* ScaledWidgetBitmap(ID2D1RenderTarget* rt, size_t frame, int dst_w, int dst_h);
  void SliceFrame(const AppearanceConfig& cfg);

  Image background_;
  ScaledBgCache bg_scaled_;
  Image widget_;
  ScaledWidgetCache widget_scaled_;
  Image frame_source_;   // 整图模式：切开前的原图
  std::array<Image, kFramePieceCount> pieces_;
  std::array<int, 4> slice_{-1, -1, -1, -1};
  bool sliced_ = false;
  std::array<ShadowCache, 2> shadows_;
  ID2D1RenderTarget* owner_ = nullptr;
  std::shared_ptr<AsyncState> async_state_;
};

// 描边：外框圆角矩形减去按四边粗细内缩的圆角矩形（奇偶填充）。内侧圆角逐角计算，粗细为 0 的边不画
void DrawPanelBorder(ID2D1Factory* factory, ID2D1RenderTarget* rt, ID2D1Brush* brush,
                     const AppearanceConfig& cfg, float w, float h, const suzu::render::Corners& corners, float scale);

// 文字填充用的图片，预乘 BGRA；读不出来时 width 为 0
struct FillImage {
  FILETIME mtime{};
  int width = 0, height = 0;
  std::vector<uint8_t> pixels;
};
FillImage LoadFillImage(const std::wstring& path);

// 四边、四角分别设置的描边，贴着 rc 的内侧。stroke 按 96 DPI，rc 和 corners 是像素
void FillSegmentedStroke(ID2D1Factory* factory, ID2D1RenderTarget* rt, ID2D1Brush* brush,
                         suzu::render::SegmentedStroke stroke, const D2D1_RECT_F& rc,
                         const suzu::render::Corners& corners, float scale);

// 四个角各有圆角的矩形，inset 是往里收多少
void FillBox(ID2D1Factory* factory, ID2D1RenderTarget* rt, const D2D1_RECT_F& rc, const suzu::render::Corners& corners, ID2D1Brush* brush);
void StrokeBox(ID2D1Factory* factory, ID2D1RenderTarget* rt, const D2D1_RECT_F& rc, const suzu::render::Corners& corners, float inset,
               ID2D1Brush* brush, float width);

// 把之后的绘制裁到候选框的圆角矩形里，析构时恢复
class PanelClip {
 public:
  PanelClip(ID2D1Factory* factory, ID2D1RenderTarget* rt, float w, float h, const suzu::render::Corners& corners);
  ~PanelClip();
  PanelClip(const PanelClip&) = delete;
  PanelClip& operator=(const PanelClip&) = delete;

 private:
  ID2D1RenderTarget* rt_ = nullptr;
  ID2D1Layer* layer_ = nullptr;
  ID2D1Geometry* geometry_ = nullptr;
};

}  // namespace suzu::win::tip
