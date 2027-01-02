#pragma once

// 从 .glb 里读一种材质的贴图

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "json_reader.h"
#include "surface_maps.h"

namespace suzu::render {

class GlbTextures {
 public:
  GlbTextures(const json::Value& root, std::string& error) : root_(root), error_(error) {}
  // 一张贴图也没有时照样返回 true
  bool Read(const json::Value& material, const uint8_t* bin, size_t bin_size, SurfaceMaps& out);
  // 合计太大时把最大的缩小一半，直到放得下。返回剩下多少像素
  size_t Fit();

 private:
  bool Fail(const char* what);
  bool One(const json::Value* slot, const char* name, bool color, TextureRef& out);
  const json::Value& root_;
  std::string& error_;
  const uint8_t* bin_ = nullptr;
  size_t bin_size_ = 0;
  std::map<std::pair<size_t, bool>, std::shared_ptr<TextureMap>> images_;  // 同一张图当颜色和当数据各存一份
  size_t pixels_ = size_t{24} << 20;  // 一个文件最多解开多少像素
};

}  // namespace suzu::render
