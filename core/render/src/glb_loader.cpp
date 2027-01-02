// glTF 2.0 二进制（.glb）→ Mesh。文件可能来自第三方主题，所有偏移与数量都先校验再读。

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "glb_textures.h"
#include "json_reader.h"
#include "suzu/render/scene_theme.h"

namespace suzu::render {
namespace {

using json::Value;
using Mat4 = std::array<double, 16>;  // 列主序
constexpr size_t kMaxFile = 8u << 20;
constexpr size_t kMaxVertices = 20000;
constexpr size_t kMaxIndices = 60000;
constexpr int kMaxNodeDepth = 32;
constexpr std::array<std::string_view, 6> kExtensions{"KHR_materials_emissive_strength", "KHR_texture_transform", "KHR_materials_transmission", "KHR_materials_ior", "KHR_materials_volume", "KHR_materials_dispersion"};
// 归一化到单位球后，所有面的面积之和、最长边之和。球面的面积约 12.6；超出很多说明大量面叠在一起，
// 每帧要反复画同一块地方
constexpr double kMaxSurface = 64.0, kMaxEdges = 4000.0;

uint32_t U32(const uint8_t* p) noexcept {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

Mat4 Mul(const Mat4& a, const Mat4& b) noexcept {
  Mat4 r{};
  for (int c = 0; c < 4; ++c) {
    for (int i = 0; i < 4; ++i) {
      for (int k = 0; k < 4; ++k) r[c * 4 + i] += a[k * 4 + i] * b[c * 4 + k];
    }
  }
  return r;
}

class GlbReader {
 public:
  GlbReader(Mesh& out, std::string& error) : out_(out), error_(error) {}

  bool Read(const uint8_t* data, size_t size) {
    if (data == nullptr || size < 20 || size > kMaxFile || std::memcmp(data, "glTF", 4) != 0 || U32(data + 4) != 2) {
      return Fail("not a glTF 2.0 binary (or larger than 8 MB)");
    }
    size_t pos = 12;
    std::string_view text;
    while (size - pos >= 8) {
      const size_t len = U32(data + pos);
      const uint32_t type = U32(data + pos + 4);
      pos += 8;
      if (len > size - pos) return Fail("truncated chunk");
      if (type == 0x4E4F534Au && text.empty()) text = {reinterpret_cast<const char*>(data + pos), len};
      if (type == 0x004E4942u && bin_ == nullptr) {
        bin_ = data + pos;
        bin_size_ = len;
      }
      pos += len;
    }
    if (!json::Parse(text, root_, error_)) return false;
    if (const Value* req = root_.Find("extensionsRequired")) {
      for (const Value& e : req->array) {
        if (std::find(kExtensions.begin(), kExtensions.end(), e.string) == kExtensions.end()) return Fail("unsupported extension " + e.string);
        needs_glass_ = needs_glass_ || (e.string != kExtensions[0] && e.string != kExtensions[1]);
      }
    }
    size_t scene = 0;
    if (const Value* v = root_.Find("scene")) {
      if (!Index(v, scene)) return Fail("bad scene index");
    }
    const Value* s = Item("scenes", scene);
    const Value* nodes = s != nullptr ? s->Find("nodes") : nullptr;
    if (nodes == nullptr) return Fail("no scene");
    const Mat4 identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (const Value& n : nodes->array) {
      if (!Node(n, identity, 0)) return false;
    }
    return Normalize();
  }

 private:
  bool Fail(const std::string& what) {
    if (error_.empty()) error_ = what;
    return false;
  }
  static bool Index(const Value* v, size_t& out) {
    if (v == nullptr || !v->Is(Value::Kind::kNumber) || v->number < 0 || v->number > 4294967295.0 ||
        v->number != std::floor(v->number)) {
      return false;
    }
    out = static_cast<size_t>(v->number);
    return true;
  }
  const Value* Item(const char* list, size_t i) const {
    const Value* v = root_.Find(list);
    return v != nullptr && i < v->array.size() ? &v->array[i] : nullptr;
  }
  template <size_t N>
  static void Numbers(const Value* v, std::array<double, N>& out) {
    if (v == nullptr || v->array.size() != N) return;
    for (size_t i = 0; i < N; ++i) out[i] = v->array[i].number;
  }

  // 取出 accessor 的起点、步长；components 为每元素分量数
  bool Accessor(size_t index, const char* type, size_t components, size_t& count, size_t& comp_type,
                const uint8_t*& base, size_t& stride) {
    const Value* a = Item("accessors", index);
    size_t view_index = 0;
    if (a == nullptr || a->Find("sparse") != nullptr || !Index(a->Find("bufferView"), view_index) ||
        !Index(a->Find("count"), count) || !Index(a->Find("componentType"), comp_type)) {
      return Fail("unsupported accessor");
    }
    const Value* t = a->Find("type");
    if (t == nullptr || t->string != type) return Fail(std::string("accessor is not ") + type);
    const size_t unit = comp_type == 5126 || comp_type == 5125 ? 4 : comp_type == 5123 ? 2 : comp_type == 5121 ? 1 : 0;
    const Value* view = Item("bufferViews", view_index);
    size_t buffer = 0, length = 0, view_off = 0, acc_off = 0;
    if (unit == 0 || view == nullptr || !Index(view->Find("buffer"), buffer) || buffer != 0 ||
        !Index(view->Find("byteLength"), length)) {
      return Fail("unsupported buffer view");
    }
    stride = unit * components;
    if ((view->Find("byteOffset") && !Index(view->Find("byteOffset"), view_off)) ||
        (a->Find("byteOffset") && !Index(a->Find("byteOffset"), acc_off)) ||
        (view->Find("byteStride") && !Index(view->Find("byteStride"), stride))) {
      return Fail("bad buffer view");
    }
    const size_t element = unit * components;
    if (bin_ == nullptr || view_off > bin_size_ || length > bin_size_ - view_off || stride < element ||
        stride > 252 || count == 0 || count > kMaxIndices || acc_off > length ||
        (count - 1) * stride + element > length - acc_off) {
      return Fail("accessor out of bounds");
    }
    base = bin_ + view_off + acc_off;
    return true;
  }

  // 贴图坐标：浮点，或者按 0 到 1 存成整数
  bool ReadCoords(const Value* index, std::vector<TexCoord>& out) {
    size_t i = 0, count = 0, comp = 0, stride = 0;
    const uint8_t* p = nullptr;
    if (!Index(index, i) || !Accessor(i, "VEC2", 2, count, comp, p, stride)) return Fail("bad texture coordinates");
    if (comp == 5125) return Fail("bad texture coordinates");
    out.resize(count);
    for (size_t k = 0; k < count; ++k) {
      float f[2];
      for (size_t c = 0; c < 2; ++c) {
        const uint8_t* q = p + k * stride + c * (comp == 5126 ? 4 : comp == 5123 ? 2 : 1);
        if (const uint32_t bits = comp == 5126 ? U32(q) : 0; comp == 5126) std::memcpy(&f[c], &bits, 4);
        else f[c] = comp == 5123 ? static_cast<float>(q[0] | (q[1] << 8)) / 65535.0f : static_cast<float>(q[0]) / 255.0f;
        if (!std::isfinite(f[c]) || std::fabs(f[c]) > 1e4f) return Fail("bad texture coordinates");
      }
      out[k] = TexCoord{f[0], f[1]};
    }
    return true;
  }

  bool ReadVec3(const Value* index, std::vector<Vec3>& out) {
    size_t i = 0, count = 0, comp = 0, stride = 0;
    const uint8_t* p = nullptr;
    if (!Index(index, i)) return Fail("missing POSITION");
    if (!Accessor(i, "VEC3", 3, count, comp, p, stride)) return false;
    if (comp != 5126) return Fail("vertex data must be float");
    out.resize(count);
    for (size_t k = 0; k < count; ++k) {
      float f[3];
      for (int c = 0; c < 3; ++c) {
        const uint32_t bits = U32(p + k * stride + c * 4);
        std::memcpy(&f[c], &bits, 4);
        if (!std::isfinite(f[c]) || std::fabs(f[c]) > 1e6f) return Fail("bad vertex value");
      }
      out[k] = Vec3{f[0], f[1], f[2]};
    }
    return true;
  }

  // 透光的几项扩展。没写 refract 的场景用不到它们，所以数值不合理时收进范围，不报错
  bool Glass(const Value& ext, const LinearColor& base, Mesh::Glass& g) {
    const Value *clear = ext.Find("KHR_materials_transmission"), *volume = ext.Find("KHR_materials_volume");
    if ((clear != nullptr && clear->Find("transmissionTexture") != nullptr) || (volume != nullptr && volume->Find("thicknessTexture") != nullptr)) {
      if (needs_glass_) return Fail("textures on transmission are not supported");
      out_.glass_textured = true;
    }
    const auto number = [](const Value* from, const char* key, double none, double lo, double hi) {
      const Value* v = from != nullptr ? from->Find(key) : nullptr;
      return static_cast<float>(v != nullptr && v->Is(Value::Kind::kNumber) && std::isfinite(v->number) ? std::clamp(v->number, lo, hi) : none);
    };
    g.amount = number(clear, "transmissionFactor", 0, 0, 1);
    g.on = g.amount > 0.0f;
    g.ior = number(ext.Find("KHR_materials_ior"), "ior", 1.5, 1, 2.5);
    g.dispersion = number(ext.Find("KHR_materials_dispersion"), "dispersion", 0, 0, 1);
    g.tint = base;
    if (volume == nullptr) return true;
    std::array<double, 3> c{1, 1, 1};
    Numbers(volume->Find("attenuationColor"), c);
    const auto sat = [](double v) { return static_cast<float>(std::clamp(v, 0.0, 1.0)); };
    g.stain = base, g.tint = LinearColor{sat(c[0]), sat(c[1]), sat(c[2])};
    g.density = 0.0f;
    // 先记着每单位长度多浓，归一化时换算成每半径
    if (const float reach = number(volume, "attenuationDistance", 0, 0, 1e9); reach > 0.0f) g.density = 1.0f / reach;
    return true;
  }

  bool Material(const Value* index, Mesh::Part& part) {
    SurfaceMaterial& m = part.material;
    m.base = LinearColor{0.8f, 0.8f, 0.8f};
    if (index == nullptr) return true;
    size_t i = 0;
    const Value* v = Index(index, i) ? Item("materials", i) : nullptr;
    if (v == nullptr) return Fail("bad material index");
    auto sat = [](double d) { return static_cast<float>(std::clamp(d, 0.0, 1.0)); };
    std::array<double, 4> base{1, 1, 1, 1};
    std::array<double, 3> emissive{0, 0, 0};
    double rough = 1.0, metal = 0.0, strength = 1.0;
    if (const Value* pbr = v->Find("pbrMetallicRoughness")) {
      Numbers(pbr->Find("baseColorFactor"), base);
      if (const Value* r = pbr->Find("roughnessFactor")) rough = r->number;
      const Value* k = pbr->Find("metallicFactor");
      metal = k != nullptr ? k->number : 1.0;  // glTF 规定没写就是金属
    }
    Numbers(v->Find("emissiveFactor"), emissive);
    if (const Value* ext = v->Find("extensions")) {
      const Value* es = ext->Find("KHR_materials_emissive_strength");
      const Value* k = es != nullptr ? es->Find("emissiveStrength") : nullptr;
      if (k != nullptr) strength = std::clamp(k->number, 0.0, 20.0);
    }
    const Value* mode = v->Find("alphaMode");
    m.base = LinearColor{sat(base[0]), sat(base[1]), sat(base[2])};
    m.opacity = mode != nullptr && mode->string == "BLEND" ? sat(base[3]) : 1.0f;
    m.roughness = sat(rough);
    m.metal = sat(metal);
    const float k = static_cast<float>(strength);
    m.emission = LinearColor{sat(emissive[0]) * k, sat(emissive[1]) * k, sat(emissive[2]) * k};
    std::shared_ptr<const SurfaceMaps>& maps = materials_[i];
    if (maps == nullptr) {
      const auto read = std::make_shared<SurfaceMaps>();
      if (!textures_.Read(*v, bin_, bin_size_, *read)) return false;
      read->tint = m.base, read->rough = m.roughness, read->metal = m.metal;
      if (read->Any()) maps = read;
    }
    part.maps = maps;
    const Value* ext = v->Find("extensions");
    return ext == nullptr || Glass(*ext, m.base, part.glass);
  }

  bool Primitive(const Value& prim, const Mat4& m) {
    size_t mode = 4;
    if (prim.Find("mode") && (!Index(prim.Find("mode"), mode) || mode != 4)) return Fail("only triangle lists are supported");
    const Value* attr = prim.Find("attributes");
    if (attr == nullptr) return Fail("missing attributes");
    std::vector<Vec3> pos, nrm;
    if (!ReadVec3(attr->Find("POSITION"), pos)) return false;
    if (attr->Find("NORMAL") && !ReadVec3(attr->Find("NORMAL"), nrm)) return false;
    if (!nrm.empty() && nrm.size() != pos.size()) return Fail("normal count mismatch");
    if (out_.positions.size() + pos.size() > kMaxVertices) return Fail("too many vertices");

    std::vector<uint32_t> idx;
    if (const Value* ref = prim.Find("indices")) {
      size_t i = 0, count = 0, comp = 0, stride = 0;
      const uint8_t* p = nullptr;
      if (!Index(ref, i)) return Fail("bad indices");
      if (!Accessor(i, "SCALAR", 1, count, comp, p, stride)) return false;
      if (comp == 5126) return Fail("bad index type");
      for (size_t k = 0; k < count; ++k) {
        const uint8_t* q = p + k * stride;
        idx.push_back(comp == 5125 ? U32(q) : comp == 5123 ? uint32_t(q[0] | (q[1] << 8)) : uint32_t(q[0]));
        if (idx.back() >= pos.size()) return Fail("index out of range");
      }
    } else {
      for (size_t k = 0; k < pos.size(); ++k) idx.push_back(static_cast<uint32_t>(k));
    }
    if (idx.size() % 3 != 0) return Fail("incomplete triangle");
    if (out_.indices.size() + idx.size() > kMaxIndices) return Fail("too many triangles");

    Mesh::Part part{};
    if (!Material(prim.Find("material"), part)) return false;
    std::vector<TexCoord> coords(pos.size());
    if (part.maps != nullptr) {
      if (attr->Find("TEXCOORD_0") == nullptr) return Fail("textured parts need TEXCOORD_0");
      if (!ReadCoords(attr->Find("TEXCOORD_0"), coords)) return false;
      if (coords.size() != pos.size()) return Fail("texture coordinate count mismatch");
    }
    part.first_index = static_cast<uint32_t>(out_.indices.size());
    part.index_count = static_cast<uint32_t>(idx.size());
    const uint32_t first = static_cast<uint32_t>(out_.positions.size());

    // 没有法线的部分按面展开，保证全网格法线数组与顶点等长
    if (nrm.empty()) {
      if (out_.positions.size() + idx.size() > kMaxVertices) return Fail("too many vertices");
      std::vector<Vec3> flat;
      std::vector<TexCoord> spread;
      for (size_t k = 0; k < idx.size(); k += 3) {
        const Vec3 a = pos[idx[k]], b = pos[idx[k + 1]], c = pos[idx[k + 2]];
        const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z}, v{c.x - a.x, c.y - a.y, c.z - a.z};
        const Vec3 n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
        flat.insert(flat.end(), {a, b, c});
        nrm.insert(nrm.end(), {n, n, n});
        spread.insert(spread.end(), {coords[idx[k]], coords[idx[k + 1]], coords[idx[k + 2]]});
      }
      pos = std::move(flat), coords = std::move(spread);
      for (size_t k = 0; k < idx.size(); ++k) idx[k] = static_cast<uint32_t>(k);
    }

    // 法线用余子式矩阵变换，非等比缩放也正确
    auto e = [&](int r, int c) { return m[static_cast<size_t>(c * 4 + r)]; };
    double cof[3][3];
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c) {
        const int r1 = (r + 1) % 3, r2 = (r + 2) % 3, c1 = (c + 1) % 3, c2 = (c + 2) % 3;
        cof[r][c] = e(r1, c1) * e(r2, c2) - e(r1, c2) * e(r2, c1);
      }
    }
    for (size_t k = 0; k < pos.size(); ++k) {
      const Vec3 v = pos[k], n = nrm[k];
      out_.positions.push_back(Vec3{static_cast<float>(e(0, 0) * v.x + e(0, 1) * v.y + e(0, 2) * v.z + e(0, 3)),
                                    static_cast<float>(e(1, 0) * v.x + e(1, 1) * v.y + e(1, 2) * v.z + e(1, 3)),
                                    static_cast<float>(e(2, 0) * v.x + e(2, 1) * v.y + e(2, 2) * v.z + e(2, 3))});
      double t[3];
      for (int r = 0; r < 3; ++r) t[r] = cof[r][0] * n.x + cof[r][1] * n.y + cof[r][2] * n.z;
      const double len = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
      const double inv = len > 0.0 ? 1.0 / len : 0.0;
      out_.normals.push_back(Vec3{static_cast<float>(t[0] * inv), static_cast<float>(t[1] * inv),
                                  static_cast<float>(t[2] * inv)});
    }
    out_.coords.insert(out_.coords.end(), coords.begin(), coords.end());
    for (uint32_t k : idx) out_.indices.push_back(first + k);
    out_.parts.push_back(part);
    return true;
  }

  bool Node(const Value& ref, const Mat4& parent, int depth) {
    size_t i = 0;
    const Value* n = Index(&ref, i) ? Item("nodes", i) : nullptr;
    if (n == nullptr || depth > kMaxNodeDepth || ++visited_ > 1024) return Fail("bad node graph");
    if (n->Find("skin") != nullptr) return Fail("skinning is not supported");
    Mat4 local{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (n->Find("matrix") != nullptr) {
      Numbers(n->Find("matrix"), local);
    } else {
      std::array<double, 3> t{0, 0, 0}, s{1, 1, 1};
      std::array<double, 4> q{0, 0, 0, 1};
      Numbers(n->Find("translation"), t);
      Numbers(n->Find("rotation"), q);
      Numbers(n->Find("scale"), s);
      const double x = q[0], y = q[1], z = q[2], w = q[3];
      local = Mat4{(1 - 2 * (y * y + z * z)) * s[0], 2 * (x * y + z * w) * s[0], 2 * (x * z - y * w) * s[0], 0,
                   2 * (x * y - z * w) * s[1], (1 - 2 * (x * x + z * z)) * s[1], 2 * (y * z + x * w) * s[1], 0,
                   2 * (x * z + y * w) * s[2], 2 * (y * z - x * w) * s[2], (1 - 2 * (x * x + y * y)) * s[2], 0,
                   t[0], t[1], t[2], 1};
    }
    const Mat4 world = Mul(parent, local);
    if (n->Find("mesh") != nullptr) {
      const Value* mesh = Index(n->Find("mesh"), i) ? Item("meshes", i) : nullptr;
      const Value* prims = mesh != nullptr ? mesh->Find("primitives") : nullptr;
      if (prims == nullptr) return Fail("bad mesh");
      for (const Value& p : prims->array) {
        if (!Primitive(p, world)) return false;
      }
    }
    if (const Value* kids = n->Find("children")) {
      for (const Value& k : kids->array) {
        if (!Node(k, world, depth + 1)) return false;
      }
    }
    return true;
  }

  // 平移到包围盒中心并缩放进单位球，主题里的 size 就是直径
  bool Normalize() {
    if (out_.indices.empty()) return Fail("no triangles");
    out_.texels = textures_.Fit();
    if (out_.texels == 0) out_.coords.clear();
    Vec3 lo = out_.positions[0], hi = lo;
    for (const Vec3& v : out_.positions) {
      if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return Fail("bad transform");
      lo = Vec3{std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
      hi = Vec3{std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
    }
    const Vec3 c{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    float r = 0.0f;
    for (Vec3& v : out_.positions) {
      v = Vec3{v.x - c.x, v.y - c.y, v.z - c.z};
      r = std::max(r, std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z));
    }
    if (!(r > 1e-9f) || !std::isfinite(r)) return Fail("degenerate mesh");
    for (Vec3& v : out_.positions) v = Vec3{v.x / r, v.y / r, v.z / r};
    for (Mesh::Part& p : out_.parts) if (p.glass.density > 0.0f) p.glass.density = std::min(p.glass.density * r, 50.0f);
    double surface = 0.0, edges = 0.0;
    for (size_t i = 0; i + 2 < out_.indices.size(); i += 3) {
      const Vec3 &a = out_.positions[out_.indices[i]], &b = out_.positions[out_.indices[i + 1]], &d = out_.positions[out_.indices[i + 2]];
      const double u[3] = {double(b.x) - a.x, double(b.y) - a.y, double(b.z) - a.z}, v[3] = {double(d.x) - a.x, double(d.y) - a.y, double(d.z) - a.z};
      const double n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
      auto len2 = [](const double* p) { return p[0] * p[0] + p[1] * p[1] + p[2] * p[2]; };
      const double w[3] = {v[0] - u[0], v[1] - u[1], v[2] - u[2]};
      surface += 0.5 * std::sqrt(len2(n));
      edges += std::sqrt(std::max({len2(u), len2(v), len2(w)}));
    }
    if (surface > kMaxSurface || edges > kMaxEdges) return Fail("too much overlapping surface");
    out_.surface = static_cast<float>(surface);
    return true;
  }

  Mesh& out_;
  std::string& error_;
  Value root_;
  GlbTextures textures_{root_, error_};
  std::map<size_t, std::shared_ptr<const SurfaceMaps>> materials_;  // 几个部分用同一种材质时共用
  const uint8_t* bin_ = nullptr;
  size_t bin_size_ = 0;
  int visited_ = 0;
  bool needs_glass_ = false;  // 文件声明离不开透光的扩展
};

}  // namespace

bool LoadGlbMesh(const uint8_t* data, size_t size, Mesh& out, std::string& error) {
  error.clear();
  Mesh mesh;
  if (!GlbReader(mesh, error).Read(data, size)) return false;
  out = std::move(mesh);
  return true;
}

}  // namespace suzu::render
