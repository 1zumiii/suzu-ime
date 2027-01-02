#include "glb_textures.h"

#include <algorithm>
#include <cmath>

namespace suzu::render {
namespace {

using json::Value;

constexpr size_t kMostTexels = size_t{4} << 20;  // 一个模型留在内存里的像素，相当于一张 2048 见方

bool Index(const Value* v, size_t& out) {
  if (v == nullptr || !v->Is(Value::Kind::kNumber) || !(v->number >= 0.0) || v->number > 4294967295.0 || v->number != std::floor(v->number)) return false;
  out = static_cast<size_t>(v->number);
  return true;
}

double Number(const Value* from, const char* key, double none, double lo, double hi) {
  const Value* v = from != nullptr ? from->Find(key) : nullptr;
  return v != nullptr && v->Is(Value::Kind::kNumber) && std::isfinite(v->number) ? std::clamp(v->number, lo, hi) : none;
}

const Value* Item(const Value& root, const char* list, const Value* index) {
  size_t i = 0;
  const Value* all = root.Find(list);
  return all != nullptr && Index(index, i) && i < all->array.size() ? &all->array[i] : nullptr;
}

TextureRef::Wrap WrapOf(const Value* sampler, const char* key) {
  const double v = Number(sampler, key, 10497, 0, 65535);
  return v == 33071 ? TextureRef::Wrap::kClamp : v == 33648 ? TextureRef::Wrap::kMirror : TextureRef::Wrap::kRepeat;
}

}  // namespace

bool GlbTextures::Fail(const char* what) {
  if (error_.empty()) error_ = what;
  return false;
}

bool GlbTextures::One(const Value* slot, const char* name, bool color, TextureRef& out) {
  const Value* use = slot != nullptr ? slot->Find(name) : nullptr;
  if (use == nullptr) return true;
  const Value* extensions = use->Find("extensions");
  const Value* move = extensions != nullptr ? extensions->Find("KHR_texture_transform") : nullptr;
  if (Number(use, "texCoord", 0, 0, 9) != 0 || Number(move, "texCoord", 0, 0, 9) != 0) return Fail("textures must use TEXCOORD_0");
  const Value* texture = Item(root_, "textures", use->Find("index"));
  const Value* image = texture != nullptr ? Item(root_, "images", texture->Find("source")) : nullptr;
  if (image == nullptr) return Fail("bad texture reference");
  const Value* view = Item(root_, "bufferViews", image->Find("bufferView"));
  size_t source = 0, offset = 0, length = 0, buffer = 0;
  if (view == nullptr || !Index(texture->Find("source"), source) || !Index(view->Find("buffer"), buffer) || buffer != 0 || !Index(view->Find("byteLength"), length) ||
      (view->Find("byteOffset") != nullptr && !Index(view->Find("byteOffset"), offset)) || bin_ == nullptr || offset > bin_size_ || length > bin_size_ - offset || length == 0) {
    return Fail("images must be embedded in the .glb");
  }
  std::shared_ptr<TextureMap>& map = images_[{source, color}];
  if (map == nullptr) {
    std::string why;
    map = DecodeTexture(bin_ + offset, length, color, pixels_, why);
    if (map == nullptr) return Fail(why.c_str());
  }
  out.map = map;
  const Value* sampler = Item(root_, "samplers", texture->Find("sampler"));
  out.wrap_u = WrapOf(sampler, "wrapS"), out.wrap_v = WrapOf(sampler, "wrapT");
  if (move == nullptr) return true;
  const auto pair = [&](const char* key, double none, size_t i) {
    const Value* v = move->Find(key);
    return v != nullptr && v->array.size() == 2 && v->array[i].Is(Value::Kind::kNumber) && std::isfinite(v->array[i].number) ? std::clamp(v->array[i].number, -1000.0, 1000.0) : none;
  };
  const double turn = Number(move, "rotation", 0, -1000, 1000), c = std::cos(turn), s = std::sin(turn), w = pair("scale", 1, 0), h = pair("scale", 1, 1);
  const double to[6] = {c * w, s * h, pair("offset", 0, 0), -s * w, c * h, pair("offset", 0, 1)};
  for (size_t i = 0; i < 6; ++i) out.to[i] = static_cast<float>(to[i]);
  out.moved = true;
  return true;
}

bool GlbTextures::Read(const Value& material, const uint8_t* bin, size_t bin_size, SurfaceMaps& maps) {
  bin_ = bin, bin_size_ = bin_size;
  const Value* pbr = material.Find("pbrMetallicRoughness");
  if (!One(pbr, "baseColorTexture", true, maps.base) || !One(pbr, "metallicRoughnessTexture", false, maps.finish) || !One(&material, "normalTexture", false, maps.normal) ||
      !One(&material, "occlusionTexture", false, maps.occlusion) || !One(&material, "emissiveTexture", true, maps.emission)) return false;
  maps.relief = static_cast<float>(Number(material.Find("normalTexture"), "scale", 1, -8, 8));
  maps.hollow = static_cast<float>(Number(material.Find("occlusionTexture"), "strength", 1, 0, 1));
  const Value* mode = material.Find("alphaMode");
  if (mode != nullptr && mode->string == "MASK") maps.cutoff = static_cast<float>(Number(&material, "alphaCutoff", 0.5, 0, 1));
  if (mode != nullptr && mode->string == "BLEND") maps.blend = true, maps.cutoff = 1.0f / 255.0f;
  if (!maps.base || !maps.base.map->clear) maps.cutoff = -1.0f, maps.blend = false;
  return true;
}

size_t GlbTextures::Fit() {
  for (;;) {
    size_t all = 0;
    TextureMap* most = nullptr;
    for (const auto& kv : images_) {
      if (kv.second == nullptr) continue;
      all += kv.second->Texels();
      if (most == nullptr || kv.second->Texels() > most->Texels()) most = kv.second.get();
    }
    if (all <= kMostTexels || most == nullptr || !most->Halve()) return all;
  }
}

}  // namespace suzu::render
