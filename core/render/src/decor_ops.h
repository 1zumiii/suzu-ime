#pragma once
// 个性装饰的绘制指令：背景图片和九宫格边缘装饰。

#include <vector>

#include "layout_parts.h"
#include "suzu/render/display_list.h"

namespace suzu::render {

/// 背景图与蒙版，裁剪在面板圆角内。panel 是面板在画布上的位置，s 是屏幕缩放
void EmitBackground(const Appearance& ap, const EffectiveLayer& layer, const RectF& panel, float radius, float s,
                    double elapsed_s, std::vector<DrawCommand>& out);

/// 边缘装饰，先四边再四角，与 Mac / Windows 原版盖缝顺序一致
void EmitFrame(const Appearance& ap, const EffectiveLayer& layer, const RectF& panel, float s,
               std::vector<DrawCommand>& out);

}  // namespace suzu::render
