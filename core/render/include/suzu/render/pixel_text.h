#pragma once

// 像素化文字里与系统无关的部分。各端用系统的文字接口把字按固定格数写在小画布上，这里把每格定成有或没有，
// 理好 emoji 的边缘，再放大到字号该有的大小。笔画只由格数决定，和字号无关。

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

#include "suzu/render/display_list.h"

namespace suzu::render::pixel_text {

// 预乘的四通道图，从上往下。透明度在第四个，前三个的顺序不限，与 ink 一致即可
struct Block {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels;
};
using Ink = std::array<uint8_t, 3>;  // 文字的颜色

// 像素字体名字里写着自己是几格画的（“12px”），按它的格数笔画才完整。没写返回 0
float OwnGrid(std::string_view family) noexcept;

// 一格多少像素。差一点就是整数的取整，边缘全是硬的；不到一个像素时返回 0，字照原样画
float CellSize(float unit) noexcept;

// 有没有不是文字颜色的格子，也就是 emoji
bool HasColor(const Block& b, const Ink& ink);

// 每格要么填满要么不要。local 为假时盖住四成半就算（像素字体、标记）；
// 为真时跟周围比，挤在一起的笔画之间留出缝，细笔画也不断。彩色的格子不动
void Harden(Block& b, bool local, const Ink& ink);

// 换掉彩色的格子。fine 是同一段字按 n 倍画的：直接按格子画，emoji 叠起来的几层会把边缘撑胖。
// 每个 emoji 在格子里摆正，左右、上下的边缘一样，圆的不会有一边像被切掉。边缘半透明，不定成有或没有
// 在 Harden 之后调
void Refine(Block& b, const Block& fine, int n, const Ink& ink);

// AI 标记直接按格子画，上下左右都对称。把画好的菱形缩成格子，线和缝会粘在一起。
// side 和 line 是边长和线宽，单位是格；边长取成单数，正中才有一格
// 标记小，跟文字用一样大的格子画不出里外两层。按 11 格左右分，每格取整数个像素，不比文字的格子 cell 粗
float MarkCell(float side, float cell);
Block Mark(MarkerKind kind, float side, float line, const Ink& ink);

// 逐格放大。格子边界落在像素中间时，那个像素按两边各占多少混色，每一笔仍一样粗
Block Enlarge(const Block& from, float cell);

}  // namespace suzu::render::pixel_text
