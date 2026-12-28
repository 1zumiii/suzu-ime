#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

#include "suzu/render/types.h"

namespace suzu::render {

// 文字的样式。长度是 96 DPI 像素，颜色一律 0xRRGGBBAA，y 向下为正，模糊半径是标准差的两倍

// 渐变的色标，2 到 4 个，位置由小到大；count 为 0 表示没有
struct ColorRamp {
  int count = 0;
  std::array<Rgba, 4> color{};
  std::array<float, 4> at{};
  bool operator==(const ColorRamp& o) const noexcept;
};
// "#FF0000@0,#00FF00@0.35,#0000FF@1"。写错时返回 false
bool ParseRamp(std::string_view text, ColorRamp& out);

enum class TextPaint : uint8_t { kSolid, kLinear, kRadial, kImage };
struct TextFill {
  TextPaint kind = TextPaint::kSolid;
  ColorRamp ramp{};
  float angle = 90.0f;   // 0 从左到右，90 从上到下
};
struct TextGlow {
  bool on = false;
  uint32_t color = 0;
  float size = 4.0f;
  float strength = 1.0f;  // 超过 1 的部分再叠一层
  bool operator==(const TextGlow& o) const { return on == o.on && color == o.color && size == o.size && strength == o.strength; }
};
enum class EdgeSide : uint8_t { kOutside, kCenter, kInside };
struct TextEdge {
  bool on = false;
  uint32_t color = 0;
  float width = 0.0f;
  EdgeSide side = EdgeSide::kOutside;
  ColorRamp ramp{};      // 有时代替 color 的颜色，不透明度仍用 color 的
  float angle = 90.0f;
  bool Shown() const noexcept { return on && width > 0.0f && (color & 0xFF) != 0; }
};
struct TextShadow {
  bool on = false;
  uint32_t color = 0;
  float x = 0.0f, y = 1.0f, blur = 2.0f;
  bool Shown() const noexcept { return on && (color & 0xFF) != 0; }
};
struct TextStyle {
  TextFill fill{};
  TextEdge edge{};
  TextShadow shadow{}, inner_shadow{};
  TextGlow glow{}, inner_glow{};
  float blur = 0.0f;
  // 和直接写字不一样
  bool Any() const noexcept { return Replaces() || edge.Shown() || shadow.Shown() || (glow.on && glow.strength > 0.0f); }
  // 字本身也要在这里画，不能再直接写一遍
  bool Replaces() const noexcept {
    return fill.kind != TextPaint::kSolid || (edge.Shown() && edge.side != EdgeSide::kOutside) || inner_shadow.Shown() ||
           (inner_glow.on && inner_glow.strength > 0.0f) || blur > 0.0f;
  }
};

// 一段文字占的地方（像素），渐变和图片按它铺开
struct TextRun {
  RectF box{};
  Rgba color{};
};
// 预乘 BGRA
struct TextImage {
  const uint8_t* pixels = nullptr;
  int width = 0, height = 0;
};

// text 是把同一种样式的几段字用白色画成的图（预乘 BGRA，彩色表情保持原色），文字的不透明度已在里面。
// 投影和发光叠到 back，描边和字叠到 front；两张都是同样大小的预乘 BGRA。style.Replaces() 为 false 时不画字本身
void PaintText(const uint8_t* text, int w, int h, const std::vector<TextRun>& runs, const TextStyle& style, const TextImage& image, float scale,
               uint8_t* back, uint8_t* front);
inline void PaintText(const uint8_t* text, int w, int h, const std::vector<TextRun>& runs, const TextStyle& style, const TextImage& image, float scale,
                      std::vector<uint8_t>& back, std::vector<uint8_t>& front) {
  PaintText(text, w, h, runs, style, image, scale, back.data(), front.data());
}

}  // namespace suzu::render
