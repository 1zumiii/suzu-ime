#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d2d1.h>
#include <suzu/render/display_list.h>

#include <vector>

namespace suzu::win::tip {

// 「天界仪轨 · Celestial Orrery」候选晶片槽位（面板本地像素坐标）
struct OrreryCrystalSlot {
  D2D1_RECT_F rect{};
  bool selected = false;
  float lift_px = 0.0f;  // 选中晶片微微升起的像素距离
};

// 从 DisplayList 中提取每个候选词的独立晶质薄片边界与选中态
std::vector<OrreryCrystalSlot> CollectOrrerySlots(const suzu::render::DisplayList& dl,
                                                  float dl_ox, float dl_oy,
                                                  float scale);

// 1. 远景深靛星雾 + 倾斜星环后半段（36 道香槟金刻度 + Syzygy 双轨流光）
void DrawOrreryBackLayer(ID2D1Factory* d2d,
                         ID2D1RenderTarget* rt,
                         ID2D1SolidColorBrush* brush,
                         float w, float h,
                         double elapsed_s, float scale);

// 2. 顶部轻盈八角切面星轨横梁（按文字真实上下边界对称包覆，确保垂直居中）
void DrawOrreryHeaderRail(ID2D1Factory* d2d,
                          ID2D1RenderTarget* rt,
                          ID2D1SolidColorBrush* brush,
                          float w, float header_top, float header_bottom,
                          float scale);

// 3. 独立悬浮的八角切面晶质薄片（含厚度、金属镶边、选中升起点亮、邻近晶片金色漫射光）
void DrawOrreryCrystalCards(ID2D1Factory* d2d,
                            ID2D1RenderTarget* rt,
                            ID2D1SolidColorBrush* brush,
                            const std::vector<OrreryCrystalSlot>& slots,
                            double elapsed_s, float scale);

// 4. 前景层：中央悬浮 3D 旋转八面体晶体（内部流动金光 + Syzygy 汇合脉动）+ 星环前半段真实遮挡
void DrawOrreryFrontLayer(ID2D1Factory* d2d,
                          ID2D1RenderTarget* rt,
                          ID2D1SolidColorBrush* brush,
                          float w, float h,
                          double elapsed_s, float scale);

}  // namespace suzu::win::tip
