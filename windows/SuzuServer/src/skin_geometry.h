#pragma once

// 个性装饰与阴影的几何计算，与 Mac 的 SkinBackground、SkinFrame、SkinImages 一一对应。
// 不依赖窗口和绘制，单测直接用。坐标 y 向下，单位是设备像素，候选框左上角为原点。

#include <array>
#include <cstdint>
#include <vector>

#include "appearance_config.h"

namespace suzu::win::tip::skin {

struct RectF {
  float left = 0, top = 0, right = 0, bottom = 0;
  float Width() const noexcept { return right - left; }
  float Height() const noexcept { return bottom - top; }
  bool Empty() const noexcept { return !(right > left && bottom > top); }
};

RectF Union(const RectF& a, const RectF& b) noexcept;
RectF Offset(const RectF& r, float dx, float dy) noexcept;

// 按高度裁切时一段图片的尺寸与摆放：段宽 tile_w、段高 tile_h，第一段左边 first_x，竖直位置 y，共 count 段。
// 像素画按整数倍放大到不低于候选框高度（多出的上下均分裁掉），其他图片等比缩放到正好等于候选框高度。
struct Strip {
  float tile_w = 0, tile_h = 0, first_x = 0, y = 0;
  int count = 0;
};
bool BackgroundStrip(float box_w, float box_h, float img_w, float img_h, bool pixelated,
                     float align, bool repeat, bool scroll, Strip& out) noexcept;

// 铺满（fill=true，多出的裁掉）或完整显示，图片居中
RectF AspectRect(float box_w, float box_h, float img_w, float img_h, bool fill) noexcept;

// 自动滚动：经过 elapsed 秒后整条向左移动的距离，到一段宽度时回到 0
float ScrollOffset(double elapsed_s, float speed_px, float tile_w) noexcept;

// 一条边上各段的起点与长度（沿边方向，从 0 到 span），与 SkinFrame.runs 相同
struct EdgeRun {
  float start = 0, length = 0;
};
std::vector<EdgeRun> FrameRuns(float span, float length, FrameEdge edge, bool pixelated);

// 一块装饰的位置：四角的内顶点对准候选框顶点，四边贴着候选框外沿。
// img_w、img_h 是图片像素，scale 是 DPI 倍数。
RectF FramePieceRect(FramePiece piece, float img_w, float img_h, const FramePart& part,
                     float box_w, float box_h, float scale) noexcept;

// 整张图按切线切成八块（中间一块不用）。切线超出图片时按图片尺寸收紧，空块宽高为 0。
struct PixelRect {
  int x = 0, y = 0, w = 0, h = 0;
};
std::array<PixelRect, kFramePieceCount> SliceRects(int w, int h, int top, int right, int bottom,
                                                   int left) noexcept;

// 挂件：高 height，宽按图片比例取整；左边、中线或右边（anchor 0、0.5、1）对齐候选框上边的
// 左端、中点或右端，再右移 x；底边高出候选框上边 y（y 正值向上）。全部是设备像素。
float WidgetWidth(int img_w, int img_h, float height_pt) noexcept;
RectF WidgetRect(float box_w, float widget_w, float widget_h, float anchor, float x,
                 float y) noexcept;

// 阴影可能画到的范围（box 向四周扩 2*radius+spread+1 再偏移），用来放大窗口。与 Mac 相同。
RectF ShadowExtent(const RectF& box, float radius, float spread, float offset_x,
                   float offset_y) noexcept;

// 高斯模糊近似：三次方框模糊的各次半径
std::array<int, 3> BoxBlurRadii(float sigma) noexcept;

// 模糊后的圆角矩形透明度蒙版。形状 shape_w×shape_h、圆角 corner，模糊 sigma；
// 蒙版四周各多出 pad 像素，宽 shape_w+2*pad、高 shape_h+2*pad，每像素一个字节。
std::vector<uint8_t> BlurredRoundedRectMask(int shape_w, int shape_h, float corner, float sigma,
                                            int& pad);
std::vector<uint8_t> BlurredRoundedRectMask(int shape_w, int shape_h, const suzu::render::Corners& corners,
                                            float sigma, int& pad);

// 阴影蒙版只按“够用”的尺寸生成，中间一列（行）拉伸到实际宽（高）。返回生成用的形状边长。
int ShadowMaskSpan(int span, float corner, int pad) noexcept;

// AI 标志（◇、❖）的排布：side 边长、gap 标志之间的距离、top 上边、lead 第一个标志前的距离。
// badge_scale 缩放时中心高度不变；offset_x 正值离候选词更远（最多左移到贴着候选字），
// offset_y 正值向上。em 是候选字号，均为设备像素；偏移按 96 DPI 像素乘 dpi_scale。
struct BadgeMetrics {
  float side = 0, gap = 0, top = 0, lead = 0;
};
BadgeMetrics BadgeLayout(float em, float side_ratio, float row_top, float line_h, float dpi_scale,
                         float badge_scale, float offset_x, float offset_y,
                         float comment_gap) noexcept;

// 候选窗缩小到 zoom 倍时标记该用的 badge_scale：在屏幕上的边长不小于 min(原边长, 10)，按 96 DPI 像素计。
// 作者调得更小的保持原样，zoom 不小于 1 时原样返回。font_size 是候选字号，side_ratio 同上。
float BadgeScaleAt(float zoom, float font_size, float side_ratio, float badge_scale) noexcept;

// 动图第几帧：各帧停留 delays 秒，循环播放。next_s 返回离下一帧还有多少秒。
size_t AnimationFrameAt(const std::vector<double>& delays, double elapsed_s,
                        double& next_s) noexcept;

}  // namespace suzu::win::tip::skin
