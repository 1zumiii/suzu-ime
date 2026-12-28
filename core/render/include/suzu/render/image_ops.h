#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "suzu/render/types.h"

namespace suzu::render {

struct ResizeOptions {
  // 缩小时对有效像素做透明边缘安全的轻度 Unsharp Mask（0 = 关闭）
  float sharpen_amount = 0.30f;
};

// 跨平台线性光预乘 Alpha 缩放管线：
// 输入/输出均为 sRGB 预乘 PBGRA（B, G, R, A 字节序，直接对接 D2D / 平台位图）。
// 内部管线：解预乘 -> sRGB->Linear -> Linear 预乘 -> 可分离 Lanczos-3 缩放
// -> 透明边缘安全轻锐化(仅缩小时) -> 解预乘 -> Linear->sRGB -> sRGB 预乘。
bool ResizePbgraLinearLanczos3(const uint8_t* src_pbgra,
                               int src_w, int src_h,
                               int dst_w, int dst_h,
                               std::vector<uint8_t>& out_pbgra,
                               ResizeOptions opt = {});

// 三次方框模糊近似高斯模糊的各次半径
std::array<int, 3> BoxBlurRadii(float sigma) noexcept;

// 生成模糊圆角矩形透明度蒙版（每像素 1 字节，宽 shape_w+2*pad，高 shape_h+2*pad）
std::vector<uint8_t> BlurredRoundedRectMask(int shape_w, int shape_h,
                                            const Corners& corners, float sigma, int& pad);
inline std::vector<uint8_t> BlurredRoundedRectMask(int shape_w, int shape_h, float corner, float sigma, int& pad) {
  return BlurredRoundedRectMask(shape_w, shape_h, EvenCorners(corner), sigma, pad);
}

// 阴影蒙版最小生成边长（九宫格拉伸优化）
int ShadowMaskSpan(int span, float corner, int pad) noexcept;

}  // namespace suzu::render
