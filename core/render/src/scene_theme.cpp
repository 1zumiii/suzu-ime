#include "suzu/render/scene_theme.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>

#include "json_reader.h"
#include "mesh_pool.h"
#include "pixel_theme.h"
#include "scene_anchor.h"
#include "scene_glow.h"
#include "scene_pager.h"
#include "scene_parts_load.h"
#include "surface_maps.h"

namespace suzu::render {
namespace {

using json::Value;
constexpr float kDeg = 3.14159265f / 180.0f;
constexpr size_t kMaxLights = 4;
constexpr double kGlowBase = 0.35;  // 发光材质的底色压到光的颜色的几成，与编辑器的 Darker 相同
constexpr size_t kMaxModels = 8;
constexpr size_t kMaxTexels = size_t{16} << 20;  // 一个场景的贴图合计多少像素
constexpr size_t kMaxRings = 8;
constexpr size_t kMaxHalos = 8;

struct TextField {
  const char* key;
  Rgba Palette::*field;
};
constexpr std::array<TextField, 7> kTextFields{{
    {"text", &Palette::text},
    {"selected", &Palette::hl_fg},
    {"preedit", &Palette::preedit},
    {"label", &Palette::label},
    {"comment", &Palette::comment},
    {"marker", &Palette::marker},
    {"badge", &Palette::badge},
}};

class ThemeReader {
 public:
  ThemeReader(const SceneAssetLoader& loader, std::string& error) : loader_(loader), error_(error) {}

  bool Read(const Value& root, SceneTheme& t) {
    float version = 0.0f;
    if (!Keys(root, "theme", {"version", "name", "template", "colors", "materials", "slots", "lights", "models", "rings", "halos",
                             "ambient", "glare", "frost", "text", "pixel", "layout", "transitions", "environment", "contact", "sprites", "particles", "pixelate", "hdr", "groups"}) || !LoadSceneGroups(root, error_) || !Num(root, "theme", "frost", 0, 0.9f, t.frost) ||
        !Num(root, "theme", "version", 1, 1, version, true) || !Str(root, "theme", "name", t.name, true) ||
        !Template(root, t) || !Choice(root, "theme", "colors", "theme", "user", t.user_colors) ||
        !Num(root, "theme", "glare", 0, 1, t.glare) || !Num(root, "theme", "contact", 0, 1, t.contact) || !Pixel(root, t) || !LoadSceneTransitions(root, t.transitions, error_) || ((t.pixel == nullptr || root.Find("materials") != nullptr) && !Materials(root, t.user_colors)) || !Slots(root, t)) {
      return false;
    }
    for (const SceneSlot* slot : {&t.panel, &t.header, &t.item, &t.selected, &t.base, &t.pager}) {
      if (slot->enabled && slot->glass.thickness > 0.0f && t.pixel == nullptr) t.transitions.select.behind_mesh = true;
      if (slot->enabled && slot->material.texture_front && slot->material.dot_strength > 0.0f && t.pixel == nullptr) t.transitions.select.behind_mesh = true;
    }
    if (const Value* a = root.Find("ambient")) {
      if (!Keys(*a, "ambient", {"color", "intensity"}) || !Light(*a, "ambient", t.ambient)) return false;
    }
    return Lights(root, t) && Environment(root, t) && Models(root, t) && Reacts(t) && Rings(root, t) && Halos(root, t) && LoadSceneSprites(root, t, error_) && LoadSceneParticles(root, t, error_) && LoadScenePixelate(root, t, error_) && LoadSceneHdr(root, t, error_) && Text(root, t);
  }

 private:
  bool Fail(const std::string& where, const std::string& what) {
    error_ = where + ": " + what;
    return false;
  }
  bool Keys(const Value& v, const std::string& where, std::initializer_list<const char*> allowed) {
    if (!v.Is(Value::Kind::kObject)) return Fail(where, "expected object");
    for (const auto& kv : v.object) {
      if (std::none_of(allowed.begin(), allowed.end(), [&](const char* k) { return kv.first == k; })) {
        return Fail(where, "unknown key '" + kv.first + "'");
      }
    }
    return true;
  }
  bool Range(const Value& v, const std::string& where, float lo, float hi, float& out) {
    if (!v.Is(Value::Kind::kNumber)) return Fail(where, "expected number");
    // 按 float 比较：0.05 写成 double 比 0.05f 小一点点，不该算越界
    const float n = static_cast<float>(v.number);
    if (n < lo || n > hi) {
      return Fail(where, "out of range [" + std::to_string(lo) + ", " + std::to_string(hi) + "]");
    }
    out = n;
    return true;
  }
  bool Num(const Value& o, const std::string& where, const char* key, float lo, float hi, float& out,
           bool required = false) {
    const Value* v = o.Find(key);
    if (v == nullptr) return !required || Fail(where, std::string("missing '") + key + "'");
    return Range(*v, where + "." + key, lo, hi, out);
  }
  template <size_t N>
  bool Nums(const Value& o, const std::string& where, const char* key,
            const std::array<std::array<float, 2>, N>& ranges, std::array<float*, N> out, bool required = false) {
    const Value* v = o.Find(key);
    if (v == nullptr) return !required || Fail(where, std::string("missing '") + key + "'");
    const std::string at = where + "." + key;
    if (!v->Is(Value::Kind::kArray) || v->array.size() != N) {
      return Fail(at, "expected " + std::to_string(N) + " numbers");
    }
    for (size_t i = 0; i < N; ++i) {
      if (!Range(v->array[i], at, ranges[i][0], ranges[i][1], *out[i])) return false;
    }
    return true;
  }
  bool Str(const Value& o, const std::string& where, const char* key, std::string& out, bool required = false) {
    const Value* v = o.Find(key);
    if (v == nullptr) return !required || Fail(where, std::string("missing '") + key + "'");
    if (!v->Is(Value::Kind::kString)) return Fail(where + "." + key, "expected string");
    out = v->string;
    return true;
  }
  bool Hex(const Value& v, const std::string& where, Rgba& out) {
    const std::string& s = v.string;
    if (!v.Is(Value::Kind::kString) || s.size() != 7 || s[0] != '#' ||
        s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) {
      return Fail(where, "expected \"#RRGGBB\"");
    }
    out = Rgba::FromHexRgb(static_cast<uint32_t>(std::stoul(s.substr(1), nullptr, 16)));
    return true;
  }
  // color × intensity
  bool Light(const Value& o, const std::string& where, LinearColor& out) {
    Rgba c{255, 255, 255, 255};
    float k = 1.0f;
    if (const Value* v = o.Find("color")) {
      if (!Hex(*v, where + ".color", c)) return false;
    }
    if (!Num(o, where, "intensity", 0, 20, k)) return false;
    out = ToLinear(c);
    out = LinearColor{out.r * k, out.g * k, out.b * k};
    return true;
  }
  bool Choice(const Value& o, const std::string& where, const char* key, const char* a, const char* b, bool& is_b) {
    std::string s = is_b ? b : a;
    if (!Str(o, where, key, s)) return false;
    if (s != a && s != b) return Fail(where + "." + key, std::string("expected '") + a + "' or '" + b + "'");
    is_b = (s == b);
    return true;
  }

  // 描边画在形状的哪一侧。没写时画在里面，早先的主题都是这样
  bool Align(const Value& o, const std::string& where, float& grow) {
    std::string s = "inside";
    if (!Str(o, where, "align", s)) return false;
    if (s != "inside" && s != "center" && s != "outside") return Fail(where + ".align", "expected 'inside', 'center' or 'outside'");
    grow = s == "inside" ? 0.0f : s == "center" ? 0.5f : 1.0f;
    return true;
  }

  bool Template(const Value& root, SceneTheme& t) {
    std::string s;
    if (root.Find("template") == nullptr) return true;
    if (!Str(root, "theme", "template", s)) return false;
    constexpr std::array<std::pair<const char*, RenderTemplateKind>, 4> kinds{{
        {"classic", RenderTemplateKind::kClassicBar},
        {"pill", RenderTemplateKind::kFloatingPill},
        {"card_grid", RenderTemplateKind::kCardGrid},
        {"minimal_inline", RenderTemplateKind::kMinimalInline},
    }};
    for (const auto& [key, kind] : kinds) {
      if (s != key) continue;
      t.has_layout_template = true;
      t.layout_template = kind;
      return true;
    }
    return Fail("theme.template", "unknown template '" + s + "'");
  }

  bool Color(const Value& o, const std::string& where, const char* key, Rgba& out, bool required = false) {
    const Value* v = o.Find(key);
    if (v == nullptr) return !required || Fail(where, std::string("missing '") + key + "'");
    return Hex(*v, where + "." + key, out);
  }
  bool Deg(const Value& o, const std::string& where, const char* key, float& out) {
    float deg = out / kDeg;
    if (!Num(o, where, key, -360, 360, deg)) return false;
    out = deg * kDeg;
    return true;
  }
  bool Depth(const Value& o, const std::string& where, float& out) { return Num(o, where, "z", -kMaxDepth, kMaxDepth, out); }
  bool Motion(const Value& o, const std::string& where, float limit, SceneMotion& out, bool deep = false) {
    const Value* m = o.Find("motion");
    if (m == nullptr) return true;
    const std::string at = where + ".motion";
    if (!(deep ? Keys(*m, at, {"amplitude", "period", "phase", "z", "phase_z"}) : Keys(*m, at, {"amplitude", "period", "phase"})) ||
        !Num(*m, at, "z", -kMaxDepth, kMaxDepth, out.z) || !Deg(*m, at, "phase_z", out.phase_z) ||
        !Nums<2>(*m, at, "amplitude", {{{-limit, limit}, {-limit, limit}}}, {&out.x, &out.y}, true) ||
        !Nums<2>(*m, at, "phase", {{{-360, 360}, {-360, 360}}}, {&out.phase_x, &out.phase_y}) ||
        !Num(*m, at, "period", 0.5f, 600, out.period_s, true)) {
      return false;
    }
    out.phase_x *= kDeg;
    out.phase_y *= kDeg;
    return true;
  }
  bool Pulse(const Value& o, const std::string& where, ScenePulse& out) {
    const Value* p = o.Find("pulse");
    if (p == nullptr) return true;
    const std::string at = where + ".pulse";
    return Keys(*p, at, {"amount", "period", "phase"}) && Num(*p, at, "amount", 0, 1, out.amount, true) &&
           Num(*p, at, "period", 0.5f, 600, out.period_s, true) && Deg(*p, at, "phase", out.phase);
  }
  // 四边和四角分别设置
  bool Segments(const Value& o, const std::string& where, SceneOutline& line) {
    const Value* v = o.Find("segments");
    if (v == nullptr) return true;
    const std::string at = where + ".segments";
    auto four = [&](const char* key, float hi, std::array<float, 4>& out) {
      const std::array<float, 2> range{0.0f, hi};
      return Nums<4>(*v, at, key, {{range, range, range, range}}, {&out[0], &out[1], &out[2], &out[3]});
    };
    line.segmented = true;
    line.stroke.sides.fill(line.width);
    line.stroke.corners.fill(line.width);
    return Keys(*v, at, {"sides", "corners", "spans", "caps"}) && four("sides", 8, line.stroke.sides) &&
           four("corners", 8, line.stroke.corners) && four("spans", 1, line.stroke.spans) &&
           Choice(*v, at, "caps", "flat", "round", line.stroke.round);
  }
  bool Outline(const Value& o, const std::string& where, SceneSlot& slot) {
    const Value* v = o.Find("outline");
    if (v == nullptr) return true;
    const std::string at = where + ".outline";
    SceneOutline& line = slot.outline;
    line.width = 1.0f;
    const Value* colors = v->Find("colors");
    if (!Keys(*v, at, {"width", "opacity", "colors", "stops", "angle", "speed", "segments", "bloom", "align"}) || !Align(*v, at, line.grow) || !Num(*v, at, "bloom", 0, 8, line.bloom) || !Num(*v, at, "width", 0, 8, line.width) ||
        !Num(*v, at, "opacity", 0, 1, line.opacity) || !Deg(*v, at, "angle", line.angle) ||
        !Deg(*v, at, "speed", slot.outline_speed) || !Segments(*v, at, line)) {
      return false;
    }
    if (colors == nullptr || !colors->Is(Value::Kind::kArray) || colors->array.empty() ||
        colors->array.size() > line.colors.size()) {
      return Fail(at + ".colors", "expected 1 to 4 colors");
    }
    for (const Value& c : colors->array) {
      if (!Hex(c, at + ".colors", line.colors[static_cast<size_t>(line.count++)])) return false;
    }
    return Stops(*v, at, colors->array.size(), line.stops, line.placed);
  }
  // 每个颜色的位置，由小到大；没写时 placed 不变
  bool Stops(const Value& o, const std::string& at, size_t count, std::array<float, 4>& out, bool& placed) {
    const Value* stops = o.Find("stops");
    if (stops == nullptr) return true;
    if (!stops->Is(Value::Kind::kArray) || stops->array.size() != count) return Fail(at + ".stops", "expected one number per color");
    for (size_t i = 0; i < count; ++i) {
      const Value& n = stops->array[i];
      out[i] = static_cast<float>(n.number);
      if (!n.Is(Value::Kind::kNumber) || !(n.number >= 0.0 && n.number <= 1.0) || (i > 0 && out[i] < out[i - 1])) {
        return Fail(at + ".stops", "expected ascending numbers from 0 to 1");
      }
    }
    placed = true;
    return true;
  }

  bool ShadowOf(const Value& o, const std::string& where, SceneSlot& slot) {
    const Value* v = o.Find("shadow");
    if (v == nullptr) return true;
    const std::string at = where + ".shadow";
    SceneShadow& w = slot.shadow;
    w.on = true;
    return Keys(*v, at, {"color", "opacity", "blur", "spread", "x", "y"}) && Color(*v, at, "color", w.color) && Num(*v, at, "opacity", 0, 1, w.opacity) &&
           Num(*v, at, "blur", 0, 40, w.blur) && Num(*v, at, "spread", 0, 20, w.spread) && Num(*v, at, "x", -40, 40, w.dx) && Num(*v, at, "y", -40, 40, w.dy);
  }

  bool Glass(const Value& o, const std::string& where, SceneSlot& slot) {
    const Value* v = o.Find("glass");
    if (v == nullptr) return true;
    const std::string at = where + ".glass";
    Rgba c{255, 255, 255, 255};
    SceneGlass& g = slot.glass;
    g.thickness = 6.0f;
    if (!Keys(*v, at, {"thickness", "bend", "dispersion", "shine", "soft", "tint", "color"}) || !Num(*v, at, "thickness", 1, 40, g.thickness) || !Num(*v, at, "bend", 0, 1, g.bend) ||
        !Num(*v, at, "dispersion", 0, 1, g.dispersion) || !Num(*v, at, "shine", 0, 4, g.shine) || !Num(*v, at, "soft", 0, 1, g.soft) || !Num(*v, at, "tint", 0, 1, g.tint) || !Color(*v, at, "color", c)) return false;
    g.color = ToLinear(c);
    return true;
  }

  // 两种以上的颜色，或自己排的位置。colors 写看上去的颜色；发光的材质里它是光的颜色，底色跟着压暗
  bool FillStops(const Value& material, const Value& g, const std::string& where, SurfaceMaterial& m) {
    const Value* colors = g.Find("colors");
    if (colors == nullptr) return g.Find("stops") == nullptr || Fail(where + ".stops", "needs 'colors'");
    const size_t n = colors->array.size();
    if (!colors->Is(Value::Kind::kArray) || n < 2 || n > m.stop_at.size()) return Fail(where + ".colors", "expected 2 to 4 colors");
    const Value* glow = material.Find("emission");
    float intensity = 1.0f;
    if (glow != nullptr && !Num(*glow, where, "intensity", 0, 20, intensity)) return false;
    for (size_t i = 0; i < n; ++i) {
      Rgba c{};
      if (!Hex(colors->array[i], where + ".colors", c)) return false;
      const LinearColor l = ToLinear(c);
      const auto dim = [](uint8_t v) { return static_cast<uint8_t>(v * kGlowBase); };
      m.stop_glow[i] = glow != nullptr ? LinearColor{l.r * intensity, l.g * intensity, l.b * intensity} : LinearColor{};
      m.stop_base[i] = glow != nullptr ? ToLinear(Rgba{dim(c.r), dim(c.g), dim(c.b), 255}) : l;
      m.stop_at[i] = static_cast<float>(i) / static_cast<float>(n - 1);
    }
    bool placed = false;
    if (!Stops(g, where, n, m.stop_at, placed)) return false;
    m.stops = static_cast<int>(n);
    m.base_end = m.stop_base[n - 1], m.emission_end = m.stop_glow[n - 1];
    m.stop_base[0] = m.base, m.stop_glow[0] = m.emission;   // 第一个就是材质自己的颜色
    return true;
  }

  // 主题可能来自第三方：只接受同目录下的普通文件名
  bool LoadModel(const std::string& file, const std::string& at, bool traced, std::shared_ptr<const Mesh>& out) {
    if (file.size() < 5 || file.substr(file.size() - 4) != ".glb" || file[0] == '.' ||
        file.find_first_of("/\\:") != std::string::npos || file.find('\0') != std::string::npos) {
      return Fail(at, "expected a plain .glb file name");
    }
    auto& cached = meshes_[{file, traced}];
    if (cached == nullptr) {
      std::vector<uint8_t> bytes;
      if (!loader_ || !loader_(file, bytes)) return Fail(at, "cannot read '" + file + "'");
      std::string why;
      cached = SharedMesh(bytes, traced, why);
      if (cached == nullptr) return Fail(at, file + ": " + why);
      texels_ += cached->texels;
      if (texels_ > kMaxTexels) return Fail(at, file + ": textures of this scene are too large, 1024 x 1024 is enough for most parts");
    }
    out = cached;
    return true;
  }

  // 铺在底板上的贴图，取自 .glb 里第一种带贴图的材质
  bool Texture(const Value& o, const std::string& where, SurfaceMaterial& m) {
    const Value* v = o.Find("texture");
    if (v == nullptr) return true;
    const std::string at = where + ".texture";
    std::string file;
    std::shared_ptr<const Mesh> mesh;
    m.map_size = 160.0f;
    if (!Keys(*v, at, {"file", "size", "offset", "relief"}) || !Str(*v, at, "file", file, true) || !Num(*v, at, "size", 8, 4000, m.map_size) ||
        !Nums<2>(*v, at, "offset", {{{-4000, 4000}, {-4000, 4000}}}, {&m.map_x, &m.map_y}) || !Num(*v, at, "relief", 0, 4, m.map_relief) || !LoadModel(file, at + ".file", false, mesh)) return false;
    return UseSurfaceMaps(*mesh, m) || Fail(at + ".file", file + ": has no textures");
  }

  bool Materials(const Value& root, bool user_colors) {
    const Value* all = root.Find("materials");
    if (all == nullptr || !all->Is(Value::Kind::kObject)) return Fail("materials", "expected object");
    for (const auto& [name, v] : all->object) {
      const std::string at = "materials." + name;
      SurfaceMaterial m{};
      if (!Keys(v, at, {"base", "opacity", "roughness", "thickness", "grain", "metal", "reflect", "lit", "emission", "gradient", "dots", "texture"}) || !Flag(v, at, "lit", m.lit) || !Texture(v, at, m)) return false;
      const Value* base = v.Find("base");
      Rgba c{};
      if (base == nullptr) return Fail(at, "missing 'base'");
      if (!Hex(*base, at + ".base", c)) return false;
      m.base = ToLinear(c);
      if (!Num(v, at, "opacity", 0, 1, m.opacity) || !Num(v, at, "roughness", 0, 1, m.roughness) ||
          !Num(v, at, "thickness", 0, 40, m.thickness) || !Num(v, at, "grain", 0, 1, m.grain) ||
          !Num(v, at, "metal", 0, 1, m.metal) || !Num(v, at, "reflect", 0, 1, m.reflect)) {
        return false;
      }
      if (const Value* e = v.Find("emission")) {
        if (!Keys(*e, at + ".emission", {"color", "intensity"}) || !Light(*e, at + ".emission", m.emission)) return false;
      }
      if (const Value* g = v.Find("gradient")) {
        // 渐变的另一端；省略的部分与起点相同
        const std::string where = at + ".gradient";
        Rgba end = c;
        m.gradient = true;
        m.emission_end = m.emission;
        if (!Keys(*g, where, {"angle", "base", "emission", "colors", "stops"}) || !Deg(*g, where, "angle", m.gradient_angle) ||
            !Color(*g, where, "base", end)) {
          return false;
        }
        m.base_end = ToLinear(end);
        if (const Value* e = g->Find("emission")) {
          if (!Keys(*e, where + ".emission", {"color", "intensity"}) || !Light(*e, where + ".emission", m.emission_end)) return false;
        }
        if (!FillStops(v, *g, where, m)) return false;
      }
      if (const Value* d = v.Find("dots")) {
        const std::string where = at + ".dots";
        m.dot_radius = 0.75f;
        m.dot_strength = 0.05f;
        m.dot_tint = d->Find("color") != nullptr;
        if (const Value* k = d->Find("shape")) {
          if (k->string == "square") m.texture = SurfaceTexture::kSquare;
          else if (k->string == "hex") m.texture = SurfaceTexture::kHex;
          else if (k->string != "dot") return Fail(where + ".shape", "expected 'dot', 'square' or 'hex'");
        }
        if (const Value* k = d->Find("layer")) {
          if (k->string != "back" && k->string != "front") return Fail(where + ".layer", "expected 'back' or 'front'");
          m.texture_front = k->string == "front" && m.texture != SurfaceTexture::kDots;
        }
        if (!Keys(*d, where, {"shape", "layer", "spacing", "radius", "strength", "color"}) || !Color(*d, where, "color", m.dot_color) || !Num(*d, where, "spacing", 4, 64, m.dot_spacing, true) ||
            !Num(*d, where, "radius", 0.25f, 8, m.dot_radius) || !Num(*d, where, "strength", 0, 1, m.dot_strength)) {
          return false;
        }
      }
      // 自发光材质看到的主要是发光的颜色
      if (const Value* e = v.Find("emission"); e != nullptr && !Color(*e, at + ".emission", "color", c)) return false;
      c.a = user_colors ? 255 : static_cast<uint8_t>(m.opacity * 255.0f + 0.5f);
      main_colors_[name] = c;
      materials_[name] = m;
    }
    return true;
  }

  bool Pixel(const Value& root, SceneTheme& t) {
    const Value *p = root.Find("pixel"), *l = root.Find("layout");
    if (p != nullptr && !ReadPixelTheme(*p, t.pixel, error_)) return false;
    if (t.pixel != nullptr) {
      t.panel_color = t.pixel->ramps[static_cast<size_t>(t.pixel->wall)].colors[1];
      t.selected_color = t.pixel->ramps[static_cast<size_t>(t.pixel->liquid)].colors[4];
    }
    return l == nullptr || ReadSceneLayout(*l, t.layout, error_);
  }

  bool Slots(const Value& root, SceneTheme& t) {
    const Value* all = root.Find("slots");
    if (all == nullptr) return t.pixel != nullptr || Fail("theme", "missing 'slots'");
    if (!Keys(*all, "slots", {"panel", "header", "item", "selected", "base", "pager"})) return false;
    bool card = false;  // 早先的写法：箭头用候选卡片的样子
    for (const auto& [name, v] : all->object) {
      const std::string at = "slots." + name;
      SceneSlot& slot = name == "panel" ? t.panel : name == "header" ? t.header : name == "item" ? t.item : name == "base" ? t.base : name == "pager" ? t.pager : t.selected;
      std::string material;
      bool chamfer = false;
      if (!Keys(v, at, {"material", "shape", "elevation", "lift", "outline", "height", "pager", "caps", "sides", "align", "fill", "corner", "glass", "shadow", "surface"}) || !LoadSurfaceFx(v, at, slot.fx, error_) || !ShadowOf(v, at, slot) || !Str(v, at, "material", material, true) ||
          !Choice(v, at, "shape", "rounded", "chamfer", chamfer) || !Num(v, at, "elevation", 0, 40, slot.elevation) ||
          !Num(v, at, "lift", 0, 20, slot.lift) || !Outline(v, at, slot) || !Glass(v, at, slot)) {
        return false;
      }
      if (name == "base" ? !Frame(v, at, t) : v.Find("height") != nullptr || v.Find("caps") != nullptr || v.Find("sides") != nullptr || v.Find("align") != nullptr || v.Find("fill") != nullptr || v.Find("corner") != nullptr) {
        return name == "base" ? false : Fail(at, "only 'base' has sides");
      }
      if (v.Find("pager") != nullptr && name != "item" && name != "base") return Fail(at + ".pager", "only 'item' and 'base' can hold the pager");
      if (name == "item" && !Flag(v, at, "pager", card)) return false;
      if (slot.lift > 0.0f && name != "selected") return Fail(at + ".lift", "only 'selected' can be lifted");
      const auto it = materials_.find(material);
      if (it == materials_.end()) return Fail(at + ".material", "undefined material '" + material + "'");
      slot.material = it->second;
      if (name == "selected") t.selected_color = main_colors_[material];
      if (name == "header") t.header_color = main_colors_[material];
      if (name == "panel" || (name == "item" && all->Find("panel") == nullptr)) t.panel_color = main_colors_[material];
      slot.shape = chamfer ? ShapeKind::kChamferRect : ShapeKind::kRoundedRect;
      slot.enabled = true;
    }
    if (card && !t.base_pager && !t.pager.enabled) t.pager = t.item;
    return true;
  }

  // 边框四边的粗细。早先的写法是上下同高的 height，加上 caps 时左右也有、箭头包在右边
  bool Frame(const Value& v, const std::string& at, SceneTheme& t) {
    float height = 6.0f;
    bool caps = false;
    if (!Num(v, at, "height", 2, 24, height) || !Flag(v, at, "caps", caps)) return false;
    t.base_sides = {height, caps ? height : 0.0f, height, caps ? height : 0.0f}, t.base_pager = caps;
    if (!Flag(v, at, "pager", t.base_pager) || !Flag(v, at, "fill", t.base_fill) || !Num(v, at, "corner", 0, 40, t.base_corner) || !Align(v, at, t.base_grow)) return false;
    const Value* sides = v.Find("sides");
    if (sides == nullptr) return true;
    if (!sides->Is(Value::Kind::kArray) || sides->array.size() != 4) return Fail(at + ".sides", "expected 4 numbers");
    for (size_t i = 0; i < 4; ++i) {
      const Value& n = sides->array[i];
      if (!n.Is(Value::Kind::kNumber) || n.number < 0 || n.number > 24) return Fail(at + ".sides", "out of range [0, 24]");
      t.base_sides[i] = static_cast<float>(n.number);
    }
    return true;
  }

  bool Anchor(const Value& o, const std::string& at, SceneAnchor& out, bool each = false) { return LoadSceneAnchor(o, at, each, out, error_); }

  bool Flag(const Value& o, const std::string& where, const char* key, bool& out) {
    const Value* v = o.Find(key);
    if (v == nullptr) return true;
    if (!v->Is(Value::Kind::kBool)) return Fail(where + "." + key, "expected true or false");
    out = v->boolean;
    return true;
  }

  // 每个部件都可以有 name（编辑器里显示）和 hidden（照常检查，但不画）
  bool Label(const Value& o, const std::string& at, bool& hidden) {
    std::string name;
    return Str(o, at, "name", name) && Flag(o, at, "hidden", hidden);
  }

  bool List(const Value& root, const char* key, size_t max, const Value*& out) {
    out = root.Find(key);
    if (out == nullptr) return true;
    if (!out->Is(Value::Kind::kArray)) return Fail(key, "expected array");
    return out->array.size() <= max || Fail(key, "at most " + std::to_string(max) + " entries");
  }

  bool Lights(const Value& root, SceneTheme& t) {
    const Value* all = nullptr;
    if (!List(root, "lights", kMaxLights, all)) return false;
    for (size_t i = 0; all != nullptr && i < all->array.size(); ++i) {
      const Value& v = all->array[i];
      const std::string at = "lights[" + std::to_string(i) + "]";
      SceneThemeLight l{};
      bool hidden = false;
      if (!Keys(v, at, {"name", "hidden", "group", "anchor", "position", "size", "color", "intensity", "shadow", "motion", "pulse", "when", "selected", "ease", "follow", "on", "states", "next"}) || !Label(v, at, hidden) || !Anchor(v, at, l.anchor) ||
          !LoadPartProps(v, at, l.props, error_) || !LoadPartStates(v, at, 0, l.props, error_) ||
          !Nums<3>(v, at, "position", {{{-4, 5}, {-4, 5}, {1, 1000}}}, {&l.u, &l.v, &l.z}, true) ||
          !Nums<2>(v, at, "size", {{{0, 2000}, {0, 2000}}}, {&l.width, &l.height}) || !Light(v, at, l.color) || !Num(v, at, "shadow", 0, 1, l.shadow) ||
          !Motion(v, at, 4, l.motion) || !Pulse(v, at, l.pulse)) {
        return false;
      }
      l.source = static_cast<int>(i);
      if (!hidden) t.lights.push_back(l);
    }
    return true;
  }

  // 没写的颜色从主题自己的光里取：天光随环境光，窗随第一盏灯。只取色相，不取强弱，灯在呼吸时映出的画面不跟着闪
  bool Environment(const Value& root, SceneTheme& t) {
    const Value* v = root.Find("environment");
    SceneEnvironment& e = t.environment;
    const auto hue = [](const LinearColor& c) {
      const float most = std::max({c.r, c.g, c.b});
      return most > 1e-3f ? LinearColor{c.r / most, c.g / most, c.b / most} : LinearColor{1.0f, 1.0f, 1.0f};
    };
    e.sky = hue(t.ambient);
    e.window = t.lights.empty() ? e.sky : hue(t.lights.front().color);
    e.ground = LinearColor{e.sky.r * 0.22f, e.sky.g * 0.22f, e.sky.b * 0.22f};
    if (v == nullptr) return true;  // 颜色仍然算好：玻璃没有环境也要有东西可映
    e.intensity = 1.0f;
    const auto color = [&](const char* key, LinearColor& out) {
      Rgba c{};
      if (!Color(*v, "environment", key, c)) return false;
      if (v->Find(key) != nullptr) out = ToLinear(c);
      return true;
    };
    return Keys(*v, "environment", {"intensity", "sky", "ground", "window", "turn", "size", "soft"}) &&
           Num(*v, "environment", "intensity", 0, 2, e.intensity) && Deg(*v, "environment", "turn", e.turn) &&
           Num(*v, "environment", "size", 0.2f, 3, e.size) && Num(*v, "environment", "soft", 0, 1, e.soft) &&
           color("sky", e.sky) && color("ground", e.ground) && color("window", e.window);
  }

  bool Glow(const Value& o, const std::string& where, SceneThemeGlow& out) {
    const Value* v = o.Find("light");
    const std::string at = where + ".light";
    return v == nullptr || (Keys(*v, at, {"color", "intensity", "height", "pulse"}) && Light(*v, at, out.color) &&
                            Num(*v, at, "height", 1, 200, out.height) && Pulse(*v, at, out.pulse));
  }

  bool Models(const Value& root, SceneTheme& t) {
    const Value* all = nullptr;
    if (!List(root, "models", kMaxModels, all)) return false;
    const std::array<std::array<float, 2>, 3> turn{{{-360, 360}, {-360, 360}, {-360, 360}}};
    for (size_t i = 0; all != nullptr && i < all->array.size(); ++i) {
      const Value& v = all->array[i];
      const std::string at = "models[" + std::to_string(i) + "]";
      SceneThemeModel m{};
      std::string file;
      bool hidden = false, back = false;
      if (!Keys(v, at, {"name", "hidden", "group", "file", "anchor", "position", "offset", "size", "rotation", "spin", "layer", "z", "motion", "light", "shadow", "gem", "refract", "texture", "bloom", "lit", "react", "squash", "bend", "perspective", "when", "selected", "ease", "follow", "on", "route", "stretch", "states", "next"}) || !LoadPartStates(v, at, 0, m.props, error_) || !LoadPartProps(v, at, m.props, error_) || !LoadModelShape(v, at, m, error_) || !Deg(v, at, "react", m.react) || !Flag(v, at, "lit", m.lit) || !Num(v, at, "bloom", 0, 8, m.bloom) ||
          !Glow(v, at, m.light) || !Num(v, at, "shadow", 0, 1, m.shadow) || !Num(v, at, "gem", 0, 1, m.gem) || !LoadModelRefract(v, at, m.refract, error_) ||
          !Label(v, at, hidden) ||
          !Motion(v, at, 400, m.motion, true) ||
          !Str(v, at, "file", file, true) || !Anchor(v, at, m.anchor, true) ||
          !Nums<2>(v, at, "position", {{{-1, 2}, {-1, 2}}}, {&m.u, &m.v}, true) ||
          !Nums<2>(v, at, "offset", {{{-200, 200}, {-200, 200}}}, {&m.offset_x, &m.offset_y}) ||
          !Num(v, at, "size", 1, 256, m.size) ||
          !Nums<3>(v, at, "rotation", turn, {&m.rotation.x, &m.rotation.y, &m.rotation.z}) ||
          !Nums<3>(v, at, "spin", turn, {&m.spin.x, &m.spin.y, &m.spin.z}) ||
          !Choice(v, at, "layer", "front", "back", back)) {
        return false;
      }
      m.z = back ? kModelBackDepth : kModelFrontDepth;
      if (!Depth(v, at, m.z)) return false;  // 写了 z 就不看 layer
      for (Vec3* a : {&m.rotation, &m.spin}) *a = Vec3{a->x * kDeg, a->y * kDeg, a->z * kDeg};
      if (!LoadModel(file, at + ".file", m.refract.on, m.mesh)) return false;
      if (m.refract.on && m.mesh->glass_textured) return Fail(at + ".file", file + ": textures on transmission are not supported");
      if (const Value* look = v.Find("texture")) {
        if (!Keys(*look, at + ".texture", {"relief", "tile"}) || !Num(*look, at + ".texture", "relief", 0, 4, m.texture_relief) || !Flag(*look, at + ".texture", "tile", m.texture_lay)) return false;
      } else if (m.mesh->texels > 0) {  // 旧版不认识贴图，写明了外观包才知道要多新的版本
        return Fail(at, file + " has textures, add \"texture\": {}");
      }
      m.source = static_cast<int>(i);
      if (!hidden) t.models.push_back(std::move(m));
    }
    return true;
  }

  static bool Reacts(SceneTheme& t) {
    t.transitions.select.parts = std::any_of(t.models.begin(), t.models.end(), [](const SceneThemeModel& m) { return m.react != 0.0f; });
    return true;
  }

  bool Rings(const Value& root, SceneTheme& t) {
    const Value* all = nullptr;
    if (!List(root, "rings", kMaxRings, all)) return false;
    for (size_t i = 0; all != nullptr && i < all->array.size(); ++i) {
      const Value& v = all->array[i];
      const std::string at = "rings[" + std::to_string(i) + "]";
      SceneThemeRing o{};
      SceneRing& r = o.ring;
      float width = 1.0f, height = 1.0f, count = 1.0f, arc = 360.0f;
      bool trail = false, hidden = false;
      if (!Keys(v, at, {"name", "hidden", "group", "anchor", "position", "size", "tilt", "width", "color", "opacity", "count", "start", "arc", "trail",
                        "ticks", "glow", "speed", "z", "light", "shadow", "bloom", "depth", "when", "selected", "ease", "follow", "on", "states", "next"}) || !LoadPartProps(v, at, o.props, error_) || !LoadPartStates(v, at, 0, o.props, error_) || !Num(v, at, "bloom", 0, 8, r.bloom) || !Num(v, at, "depth", 0, 1, r.depth) ||
          !Glow(v, at, o.light) || !Num(v, at, "shadow", 0, 1, o.shadow) ||
          !Label(v, at, hidden) || !Depth(v, at, o.z) ||
          !Anchor(v, at, o.anchor, true) || !Nums<2>(v, at, "position", {{{-1, 2}, {-1, 2}}}, {&o.u, &o.v}) ||
          !Nums<2>(v, at, "size", {{{0.05f, 4}, {0.05f, 4}}}, {&width, &height}, true) || !Deg(v, at, "tilt", r.tilt) ||
          !Num(v, at, "width", 0.25f, 16, r.width) || !Color(v, at, "color", r.color, true) ||
          !Nums<2>(v, at, "opacity", {{{0, 1}, {0, 1}}}, {&r.back, &r.front}) || !Num(v, at, "count", 1, 120, count) ||
          !Deg(v, at, "start", r.start) || !Num(v, at, "arc", 1, 360, arc) || !Flag(v, at, "trail", trail) ||
          !Num(v, at, "ticks", 0, 40, r.radial) || !Num(v, at, "glow", 0, 40, r.glow) || !Deg(v, at, "speed", o.speed)) {
        return false;
      }
      o.half_u = width * 0.5f;
      o.half_v = height * 0.5f;
      r.count = static_cast<int>(count);
      r.arc = arc * kDeg;
      if (trail) r.trail = o.speed < 0.0f ? -1.0f : 1.0f;  // 拖在运动方向的后面
      o.source = static_cast<int>(i);
      if (!hidden) t.rings.push_back(o);
    }
    return true;
  }

  bool Halos(const Value& root, SceneTheme& t) {
    const Value* all = nullptr;
    if (!List(root, "halos", kMaxHalos, all)) return false;
    for (size_t i = 0; all != nullptr && i < all->array.size(); ++i) {
      const Value& v = all->array[i];
      const std::string at = "halos[" + std::to_string(i) + "]";
      SceneThemeHalo h{};
      float width = 1.0f, height = 1.0f;
      bool hidden = false;
      if (!Keys(v, at, {"name", "hidden", "group", "anchor", "position", "offset", "size", "diameter", "color", "opacity", "z", "motion", "pulse", "when", "selected", "ease", "follow", "on", "states", "next"}) || !LoadPartStates(v, at, 0, h.props, error_) ||
          !LoadPartProps(v, at, h.props, error_) || !Label(v, at, hidden) || !Depth(v, at, h.z) ||
          !Anchor(v, at, h.anchor, true) || !Nums<2>(v, at, "position", {{{-1, 2}, {-1, 2}}}, {&h.u, &h.v}) ||
          !Nums<2>(v, at, "offset", {{{-200, 200}, {-200, 200}}}, {&h.offset_x, &h.offset_y}) ||
          !Nums<2>(v, at, "size", {{{0.05f, 4}, {0.05f, 4}}}, {&width, &height}) ||
          !Num(v, at, "diameter", 1, 400, h.size) || !Color(v, at, "color", h.color, true) ||
          !Num(v, at, "opacity", 0, 1, h.opacity) || !Motion(v, at, 400, h.motion, true) || !Pulse(v, at, h.pulse)) {
        return false;
      }
      h.half_u = width * 0.5f;
      h.half_v = height * 0.5f;
      h.source = static_cast<int>(i);
      if (!hidden) t.halos.push_back(h);
    }
    return true;
  }

  bool Text(const Value& root, SceneTheme& t) {
    const Value* v = root.Find("text");
    if (v == nullptr) return true;
    if (!v->Is(Value::Kind::kObject)) return Fail("text", "expected object");
    for (const auto& kv : v->object) {
      if (std::none_of(kTextFields.begin(), kTextFields.end(), [&](const TextField& f) { return kv.first == f.key; })) {
        return Fail("text", "unknown key '" + kv.first + "'");
      }
      if (!Hex(kv.second, "text." + kv.first, t.text[kv.first])) return false;
    }
    return true;
  }

  const SceneAssetLoader& loader_;
  std::string& error_;
  std::map<std::string, SurfaceMaterial> materials_;
  std::map<std::string, Rgba> main_colors_;
  std::map<std::pair<std::string, bool>, std::shared_ptr<const Mesh>> meshes_;  // 文件名，要不要折射
  size_t texels_ = 0;
};

}  // namespace

void SceneTheme::ApplyTextColors(Palette& palette) const {
  for (const TextField& f : kTextFields) {
    const auto it = text.find(f.key);
    if (it != text.end()) palette.*(f.field) = it->second;
  }
}

bool LoadSceneTheme(std::string_view text, const SceneAssetLoader& loader, SceneTheme& out, std::string& error) {
  Value root;
  if (!json::Parse(text, root, error)) return false;
  SceneTheme t;
  if (!ThemeReader(loader, error).Read(root, t)) return false;
  static std::atomic<uint64_t> serial{0};
  t.serial = ++serial, t.NumberStates();
  out = std::move(t);
  return true;
}

std::vector<ScenePart> CollectSceneParts(const DisplayList& list, const SceneTheme& theme, float s) {
  std::vector<ScenePart> out;
  const Anchors anchors(list, theme, s);
  auto add = [&](ScenePartKind kind, const auto& t) -> ScenePart* {
    ScenePart p{};
    if (!anchors.Has(t.anchor)) return nullptr;
    p.anchor = anchors.Of(t.anchor);
    p.x = p.anchor.left + p.anchor.Width() * t.u, p.y = p.anchor.top + p.anchor.Height() * t.v;
    p.kind = kind;
    p.index = t.source;
    out.push_back(p);
    return &out.back();
  };
  // 深度相同时按这里的先后
  std::vector<std::pair<float, ScenePart>> sorted;
  auto place = [&](ScenePart* p, float z, float reach) {
    p->behind = z + reach < 0.0f;
    sorted.emplace_back(z, *p);
    out.pop_back();
  };
  for (const SceneThemeHalo& h : theme.halos) {
    ScenePart* p = add(ScenePartKind::kHalo, h);
    if (p == nullptr) continue;
    p->x += h.offset_x * s;
    p->y += h.offset_y * s;
    p->half_w = h.size > 0.0f ? h.size * 0.5f * s : p->anchor.Width() * h.half_u;
    p->half_h = h.size > 0.0f ? h.size * 0.5f * s : p->anchor.Height() * h.half_v;
    place(p, h.z, 0.0f);
  }
  for (const SceneThemeRing& r : theme.rings) {
    ScenePart* p = add(ScenePartKind::kRing, r);
    if (p == nullptr) continue;
    p->half_w = p->anchor.Width() * r.half_u;
    p->half_h = p->anchor.Height() * r.half_v;
    p->tilt = r.ring.tilt;
    p->stroke = std::max(r.ring.width, r.ring.radial) * s;
    place(p, r.z, kRingReach);
  }
  for (const SceneThemeModel& m : theme.models) {
    ScenePart* p = add(ScenePartKind::kModel, m);
    if (p == nullptr) continue;
    p->x += m.offset_x * s;
    p->y += m.offset_y * s;
    p->half_w = p->half_h = m.size * s * 0.5f;
    StretchedHalf(m, p->anchor, s, p->half_w, p->half_h);
    place(p, m.z, 0.0f);
  }
  for (const SceneThemeSprite& m : theme.sprites) {
    ScenePart* p = add(ScenePartKind::kSprite, m);
    if (p == nullptr) continue;
    p->x += m.offset_x * s;
    p->y += m.offset_y * s;
    SpriteHalf(m, p->anchor, s, p->half_w, p->half_h);
    place(p, m.z, 0.0f);
  }
  for (const SceneThemeParticles& m : theme.particles) {
    ScenePart* p = add(ScenePartKind::kParticles, m);
    if (p == nullptr) continue;
    const bool edge = m.from == ParticleFrom::kEdge, span = m.from == ParticleFrom::kSpan;
    if (edge) p->x = (p->anchor.left + p->anchor.right) * 0.5f, p->y = (p->anchor.top + p->anchor.bottom) * 0.5f;
    p->x += m.offset_x * s, p->y += m.offset_y * s;
    p->half_w = edge ? p->anchor.Width() * 0.5f : std::max(8.0f * s, span ? p->anchor.Width() * m.span_u * 0.5f : 0.0f);
    p->half_h = edge ? p->anchor.Height() * 0.5f : std::max(8.0f * s, span ? p->anchor.Height() * m.span_v * 0.5f : 0.0f);
    place(p, m.z, 0.0f);
  }
  std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  for (const auto& kv : sorted) out.push_back(kv.second);
  for (const SceneThemeLight& l : theme.lights) add(ScenePartKind::kLight, l);
  return out;
}

// 留边按 step 一档往上取。上次的还够用、又没有多出太多时照旧，来回拖动也不换大小
static CanvasMargins Roomy(CanvasMargins need, const CanvasMargins& kept, int step) noexcept {
  const auto side = [step](int& v, int last) { v = last >= v && last - v <= 2 * step ? last : (v + step) / step * step; };
  side(need.left, kept.left), side(need.top, kept.top), side(need.right, kept.right), side(need.bottom, kept.bottom);
  return need;
}

bool BuildScene(const DisplayList& list, const SceneTheme& theme, float s, double elapsed_s, SceneFrame& out,
                size_t max_pixels, const SceneReactions* react) {
  const bool roomy = out.roomy;
  const CanvasMargins kept = out.kept;
  out = SceneFrame{};
  out.roomy = roomy;
  if (!(s > 0.0f) || list.canvas_w <= 0 || list.canvas_h <= 0) return false;
  Scene& sc = out.scene;
  sc.ambient = theme.ambient;
  sc.glare = theme.glare, sc.bloom_unit = s, sc.linear = theme.linear, sc.hdr = theme.hdr;
  sc.environment = theme.environment, sc.contact = theme.contact;

  const Anchors anchors(list, theme, s);
  auto add = [&](const SceneSlot& slot, const RectF& rect, const Corners& corners) {
    if (!slot.enabled) return;
    SceneElement e{};
    e.shape = slot.shape;
    e.rect = rect;
    e.corner = Largest(corners), e.corners = corners, e.split = Uneven(corners);
    e.shadow = slot.shadow;
    for (float* v : {&e.shadow.blur, &e.shadow.spread, &e.shadow.dx, &e.shadow.dy}) *v *= s;
    e.elevation = slot.elevation * s;
    e.material = slot.material;
    e.material.thickness *= s;
    e.material.dot_spacing *= s;
    e.material.dot_radius *= s;
    if (e.material.maps != nullptr) {
      for (float* v : {&e.material.map_size, &e.material.map_x, &e.material.map_y}) *v *= s;
      // 各块底板从候选框的左上角排起，纹理连成一片；选中框会滑动，从它自己的角上排
      if (const RectF& panel = anchors.Of(SceneAnchor::kPanel); &slot != &theme.selected && anchors.Has(SceneAnchor::kPanel)) e.material.map_x += panel.left - rect.left, e.material.map_y += panel.top - rect.top;
    }
    e.outline = slot.outline;
    e.glass = slot.glass, e.glass.thickness *= s, e.fx = slot.fx.At(s, elapsed_s);
    e.outline.width *= s;
    for (float& w : e.outline.stroke.sides) w *= s;
    for (float& w : e.outline.stroke.corners) w *= s;
    e.outline.angle = Turned(slot.outline.angle, slot.outline_speed, elapsed_s);
    sc.elements.push_back(e);
  };
  const BaseFrame frame = theme.base.enabled ? BaseBars(list, s, theme.base_sides, theme.base_grow, theme.base_pager) : BaseFrame{};
  // 设了边框外沿的角：边框画成一整圈，里面的东西按同样的外沿裁
  const bool cut = !frame.bars.empty() && theme.base_corner >= 0.0f;
  const float cut_corner = std::min(theme.base_corner * s, std::min(frame.outer.Width(), frame.outer.Height()) * 0.5f);
  // 拼音行：左右与面板留边，上下包住文字
  const RectF& header = list.header;
  for (const DrawCommand& c : list.commands) {
    if (c.kind != DrawOpKind::kFillRoundedRect) continue;
    const bool panel = c.layer == RenderLayer::kPanelFill;
    if (!panel && c.layer != RenderLayer::kHighlight) continue;
    if (panel) {
      if (theme.panel.enabled) out.panel = static_cast<int>(sc.elements.size());
      // 边框在外面贴着直边，里面的底板不留圆角，免得四角漏缝
      const auto& w = theme.base_sides;
      const bool framed = theme.base.enabled && theme.base_grow > 0.0f && ((w[0] > 0.0f && w[2] > 0.0f) || (w[1] > 0.0f && w[3] > 0.0f));
      add(theme.panel, c.rect, framed || cut ? Corners{} : c.AllCorners());
      // 没有候选卡片时整块都是缝，不填
      if (theme.base.enabled && theme.base_fill && theme.item.enabled) {
        SceneSlot fill = theme.base;
        fill.elevation = 0.0f, fill.shadow = SceneShadow{}, fill.outline = SceneOutline{}, fill.shape = ShapeKind::kRoundedRect;
        add(fill, c.rect, framed || cut ? Corners{} : c.AllCorners());
      }
      if (header.bottom > header.top) {
        add(theme.header, RectF{std::round(c.rect.left + 8.0f * s), std::round(header.top - 4.5f * s),
                                std::round(c.rect.right - 8.0f * s), std::round(header.bottom + 4.5f * s)}, EvenCorners(c.radius));
      }
      continue;
    }
    RectF rect = c.rect;
    if (c.selected) {
      const float lift = SceneTextLift(theme, c, s);
      rect.top -= lift;
      rect.bottom -= lift;
    }
    if (c.selected && theme.selected.enabled) out.selected = static_cast<int>(sc.elements.size());
    add(c.selected ? theme.selected : theme.item, rect, c.AllCorners());
  }

  if (RectF rect; theme.pager.enabled && PagerCard(list, s, rect)) {
    const auto card = std::find_if(list.commands.begin(), list.commands.end(), [](const DrawCommand& c) { return c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight; });
    add(theme.pager, rect, card->AllCorners());
  }

  if (theme.base.enabled) {
    if (cut) {
      for (SceneElement& e : sc.elements) e.clip = frame.outer, e.clip_corner = cut_corner, e.clip_shape = theme.base.shape;
      add(theme.base, frame.outer, EvenCorners(cut_corner));
      SceneElement& ring = sc.elements.back();
      ring.hole = frame.inner;
      // 斜边与直边一样厚
      const float in = std::max(0.0f, cut_corner - frame.width * (theme.base.shape == ShapeKind::kChamferRect ? 0.586f : 1.0f));
      ring.hole_left = in, ring.hole_right = frame.block ? std::min(in, frame.corner) : in;
    } else {
      for (const RectF& bar : frame.bars) add(theme.base, bar, EvenCorners(frame.corner));
    }
    if (theme.base_grow > 0.0f && !frame.bars.empty()) {
      const RectF& o = frame.outer;
      out.solid = RectF{std::min(0.0f, o.left), std::min(0.0f, o.top), std::max(static_cast<float>(list.canvas_w), o.right), std::max(static_cast<float>(list.canvas_h), o.bottom)};
    }
  }

  const int cell = theme.pixel_cell > 0.0f ? static_cast<int>(std::lround(theme.pixel_cell * s)) : 0;
  const PartPlacer placer(list, anchors, react, s, cell > 1 ? static_cast<float>(cell) : 0.0f, elapsed_s);
  std::vector<SceneLight> widest;  // 灯会变大变小时，投影的留边按最大的算
  placer.Lights(theme, sc, widest);
  placer.Models(theme, sc);
  placer.Sprites(theme, sc);
  placer.Particles(theme, sc);
  placer.Rings(theme, sc);
  placer.Halos(theme, sc);

  // 画布外扩由投影与模型范围算出，不为具体主题写死
  RectF box{0.0f, 0.0f, static_cast<float>(list.canvas_w), static_cast<float>(list.canvas_h)};
  const std::function<void(float, float, float, float)> include = [&](float l, float t, float r, float b) {
    box = RectF{std::min(box.left, l), std::min(box.top, t), std::max(box.right, r), std::max(box.bottom, b)};
  };
  for (const SceneElement& e : sc.elements) {
    const float m = std::max(SceneElementMargin(e, widest), std::ceil(OutlineReach(e.outline)));
    include(e.rect.left - m, e.rect.top - m, e.rect.right + m, e.rect.bottom + m);
  }
  placer.Reach(theme, include);
  placer.ParticleReach(theme, include);
  std::shared_ptr<PixelFrame> pixel = theme.pixel != nullptr ? BuildPixelFrame(list, theme.pixel, s, elapsed_s) : nullptr;
  if (pixel != nullptr) {
    const float c = static_cast<float>(pixel->cell);
    include(pixel->x0 * c, pixel->y0 * c, pixel->x1 * c, pixel->y1 * c);
  }
  CanvasMargins edge{static_cast<int>(std::ceil(-box.left)), static_cast<int>(std::ceil(-box.top)),
                     static_cast<int>(std::ceil(box.right)) - list.canvas_w, static_cast<int>(std::ceil(box.bottom)) - list.canvas_h};
  if (cell > 1) for (int* v : {&edge.left, &edge.top}) *v = (*v + cell - 1) / cell * cell;  // 格子从候选框的原点排起
  else if (roomy) edge = out.kept = Roomy(edge, kept, std::max(8, static_cast<int>(16.0f * s)));
  if (max_pixels > 0) out.clipped = FitMargins(list.canvas_w, list.canvas_h, max_pixels, edge);
  out.origin_x = edge.left;
  out.origin_y = edge.top;
  sc.width = edge.left + list.canvas_w + edge.right;
  sc.height = edge.top + list.canvas_h + edge.bottom;
  const float ox = static_cast<float>(out.origin_x), oy = static_cast<float>(out.origin_y);
  if (pixel != nullptr) pixel->origin_x = out.origin_x, pixel->origin_y = out.origin_y, sc.pixel = pixel;
  for (SceneElement& e : sc.elements) {
    e.rect = RectF{e.rect.left + ox, e.rect.top + oy, e.rect.right + ox, e.rect.bottom + oy};
    if (!e.clip.Empty()) e.clip = RectF{e.clip.left + ox, e.clip.top + oy, e.clip.right + ox, e.clip.bottom + oy};
    if (!e.hole.Empty()) e.hole = RectF{e.hole.left + ox, e.hole.top + oy, e.hole.right + ox, e.hole.bottom + oy};
  }
  for (SceneLight& l : sc.lights) {
    l.position.x += ox;
    l.position.y += oy;
  }
  for (SceneGlow& g : sc.glows) {
    g.position.x += ox;
    g.position.y += oy;
    for (SceneGlow::Point& p : g.tail) p.x += ox, p.y += oy;
  }
  for (SceneModel& m : sc.models) {
    m.x += ox;
    m.y += oy;
  }
  for (SceneRing& r : sc.rings) {
    r.x += ox;
    r.y += oy;
  }
  for (SceneHalo& h : sc.halos) {
    h.x += ox;
    h.y += oy;
  }
  for (SceneSprite& p : sc.sprites) p.x += ox, p.y += oy;
  for (SceneParticles& g : sc.particles) for (SceneParticle& p : g.all) p.x += ox, p.y += oy;
  sc.pixelate = ScenePixelate{cell, theme.pixel_levels};
  return true;
}

}  // namespace suzu::render
