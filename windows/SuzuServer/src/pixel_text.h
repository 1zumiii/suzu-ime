#pragma once

// 像素化文字：先按每个字固定格数写在小画布上，每格定成有或没有，再放大到字号该有的大小。
// 笔画只由格数决定，和字号无关。规则与 Mac 的 PixelText.swift 相同。

#include <cstdint>
#include <string_view>
#include <vector>

namespace suzu::win::tip::pixel {

// 预乘 BGRA，从上往下
struct Block {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels;
};

// 像素字体名字里写着自己是几格画的（“12px”），按它的格数笔画才完整。没写返回 0
float OwnGrid(std::wstring_view family) noexcept;

// 一格多少像素。差一点就是整数的取整，边缘全是硬的；不到一个像素时返回 0，字照原样画
float CellSize(float unit) noexcept;

// 每格要么填满要么不要。local 为假时盖住四成半就算（像素字体、标记）；
// 为真时跟周围比，挤在一起的笔画之间留出缝，细笔画也不断
void Harden(Block& b, bool local);

// 逐格放大。格子边界落在像素中间时，那个像素按两边各占多少混色，每一笔仍一样粗
Block Enlarge(const Block& from, float cell);

}  // namespace suzu::win::tip::pixel
