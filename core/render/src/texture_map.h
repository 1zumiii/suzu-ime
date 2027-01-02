#pragma once

// 一张贴图和它逐级缩小一半的各份。缩得很小时取小的那份，纹理不会闪

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "simd4.h"
#include "suzu/render/scene.h"

namespace suzu::render {

struct TextureMap {
  struct Level {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
  };
  std::vector<Level> levels;  // 从大到小，最后一份是一个点
  bool color = false;         // 存的是 sRGB 颜色，取样时换成线性
  bool clear = false;         // 有透明的地方
  std::array<float, 4> mean{};  // 整张的平均，取样后的单位
  size_t Texels() const noexcept { return levels.empty() ? 0 : static_cast<size_t>(levels[0].w) * static_cast<size_t>(levels[0].h); }
  // 去掉最大的一份，省一大半内存
  bool Halve();
};

// PNG 或 JPEG。pixels 为还能解开多少像素，用掉多少减多少；文件可能来自第三方，先看大小再解
std::shared_ptr<TextureMap> DecodeTexture(const uint8_t* data, size_t size, bool color, size_t& pixels, std::string& error);

// 屏幕上一个像素在贴图里占多大一块
struct TextureSpot {
  float u = 0.0f, v = 0.0f;
  float ux = 0.0f, vx = 0.0f, uy = 0.0f, vy = 0.0f;  // 往右、往下一个像素时 u、v 变多少
};

// 材质里用到的一张：怎么重复、怎么挪
struct TextureRef {
  enum class Wrap : uint8_t { kRepeat, kClamp, kMirror };
  std::shared_ptr<TextureMap> map;
  Wrap wrap_u = Wrap::kRepeat, wrap_v = Wrap::kRepeat;
  std::array<float, 6> to{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};  // KHR_texture_transform，两行三列
  bool moved = false;
  explicit operator bool() const noexcept { return map != nullptr; }
  // 大小、重复和挪法都一样，取的位置就一样
  bool Like(const TextureRef& o) const noexcept {
    return map->levels.size() == o.map->levels.size() && map->levels[0].w == o.map->levels[0].w && map->levels[0].h == o.map->levels[0].h && wrap_u == o.wrap_u && wrap_v == o.wrap_v && moved == o.moved && (!moved || to == o.to);
  }
  // 只要透明度，不插值到两份之间
  float Alpha(const TextureSpot& s) const noexcept;
};

// 一处要取哪些点、各占多少。几张贴图的大小和铺法相同时算一次就够。
// 斜着看的面沿长的方向多取几处，不糊成一片
class TextureCut {
 public:
  TextureCut(const TextureRef& r, const TextureSpot& s) noexcept;
  // 依次为 r、g、b、a，颜色已换成线性
  F4 Take(const TextureMap& m) const noexcept;

 private:
  struct Corner {
    std::array<uint32_t, 4> at;
    std::array<float, 4> k;
    uint8_t level;
  };
  std::array<Corner, 8> corners_;
  size_t count_ = 0;
};

}  // namespace suzu::render
