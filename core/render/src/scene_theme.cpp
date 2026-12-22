#include "suzu/render/scene_theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>

#include "json_reader.h"

namespace suzu::render {
namespace {

using json::Value;
constexpr float kDeg = 3.14159265f / 180.0f;
constexpr size_t kMaxLights = 4;
constexpr size_t kMaxModels = 8;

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
    if (!Keys(root, "theme", {"version", "name", "materials", "slots", "lights", "models", "ambient", "glare", "text"}) ||
        !Num(root, "theme", "version", 1, 1, version, true) || !Str(root, "theme", "name", t.name, true) ||
        !Num(root, "theme", "glare", 0, 1, t.glare) || !Materials(root) || !Slots(root, t)) {
      return false;
    }
    if (const Value* a = root.Find("ambient")) {
      if (!Keys(*a, "ambient", {"color", "intensity"}) || !Light(*a, "ambient", t.ambient)) return false;
    }
    return Lights(root, t) && Models(root, t) && Text(root, t);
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
    if (v.number < lo || v.number > hi) {
      return Fail(where, "out of range [" + std::to_string(lo) + ", " + std::to_string(hi) + "]");
    }
    out = static_cast<float>(v.number);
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

  bool Materials(const Value& root) {
    const Value* all = root.Find("materials");
    if (all == nullptr || !all->Is(Value::Kind::kObject)) return Fail("materials", "expected object");
    for (const auto& [name, v] : all->object) {
      const std::string at = "materials." + name;
      SurfaceMaterial m{};
      if (!Keys(v, at, {"base", "opacity", "roughness", "thickness", "grain", "emission"})) return false;
      const Value* base = v.Find("base");
      Rgba c{};
      if (base == nullptr) return Fail(at, "missing 'base'");
      if (!Hex(*base, at + ".base", c)) return false;
      m.base = ToLinear(c);
      if (!Num(v, at, "opacity", 0, 1, m.opacity) || !Num(v, at, "roughness", 0, 1, m.roughness) ||
          !Num(v, at, "thickness", 0, 40, m.thickness) || !Num(v, at, "grain", 0, 1, m.grain)) {
        return false;
      }
      if (const Value* e = v.Find("emission")) {
        if (!Keys(*e, at + ".emission", {"color", "intensity"}) || !Light(*e, at + ".emission", m.emission)) return false;
      }
      materials_[name] = m;
    }
    return true;
  }

  bool Slots(const Value& root, SceneTheme& t) {
    const Value* all = root.Find("slots");
    if (all == nullptr) return Fail("theme", "missing 'slots'");
    if (!Keys(*all, "slots", {"panel", "item", "selected"})) return false;
    for (const auto& [name, v] : all->object) {
      const std::string at = "slots." + name;
      SceneSlot& slot = name == "panel" ? t.panel : name == "item" ? t.item : t.selected;
      std::string material;
      bool chamfer = false;
      if (!Keys(v, at, {"material", "shape", "elevation"}) || !Str(v, at, "material", material, true) ||
          !Choice(v, at, "shape", "rounded", "chamfer", chamfer) || !Num(v, at, "elevation", 0, 40, slot.elevation)) {
        return false;
      }
      const auto it = materials_.find(material);
      if (it == materials_.end()) return Fail(at + ".material", "undefined material '" + material + "'");
      slot.material = it->second;
      slot.shape = chamfer ? ShapeKind::kChamferRect : ShapeKind::kRoundedRect;
      slot.enabled = true;
    }
    return true;
  }

  bool Anchor(const Value& o, const std::string& at, SceneAnchor& out) {
    bool selected = false;
    if (!Choice(o, at, "anchor", "panel", "selected", selected)) return false;
    out = selected ? SceneAnchor::kSelected : SceneAnchor::kPanel;
    return true;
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
      if (!Keys(v, at, {"anchor", "position", "size", "color", "intensity", "motion"}) || !Anchor(v, at, l.anchor) ||
          !Nums<3>(v, at, "position", {{{-4, 5}, {-4, 5}, {1, 1000}}}, {&l.u, &l.v, &l.z}, true) ||
          !Nums<2>(v, at, "size", {{{0, 2000}, {0, 2000}}}, {&l.width, &l.height}) || !Light(v, at, l.color)) {
        return false;
      }
      if (const Value* m = v.Find("motion")) {
        if (!Keys(*m, at + ".motion", {"amplitude", "period"}) ||
            !Nums<2>(*m, at + ".motion", "amplitude", {{{-4, 4}, {-4, 4}}},
                     {&l.motion.amplitude_u, &l.motion.amplitude_v}, true) ||
            !Num(*m, at + ".motion", "period", 0.5f, 600, l.motion.period_s, true)) {
          return false;
        }
      }
      t.lights.push_back(l);
    }
    return true;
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
      if (!Keys(v, at, {"file", "anchor", "position", "offset", "size", "rotation", "spin", "layer"}) ||
          !Str(v, at, "file", file, true) || !Anchor(v, at, m.anchor) ||
          !Nums<2>(v, at, "position", {{{-1, 2}, {-1, 2}}}, {&m.u, &m.v}, true) ||
          !Nums<2>(v, at, "offset", {{{-200, 200}, {-200, 200}}}, {&m.offset_x, &m.offset_y}) ||
          !Num(v, at, "size", 1, 256, m.size) ||
          !Nums<3>(v, at, "rotation", turn, {&m.rotation.x, &m.rotation.y, &m.rotation.z}) ||
          !Nums<3>(v, at, "spin", turn, {&m.spin.x, &m.spin.y, &m.spin.z}) ||
          !Choice(v, at, "layer", "front", "back", m.behind)) {
        return false;
      }
      for (Vec3* a : {&m.rotation, &m.spin}) *a = Vec3{a->x * kDeg, a->y * kDeg, a->z * kDeg};
      // 主题可能来自第三方：只接受同目录下的普通文件名
      if (file.size() < 5 || file.substr(file.size() - 4) != ".glb" || file[0] == '.' ||
          file.find_first_of("/\\:") != std::string::npos || file.find('\0') != std::string::npos) {
        return Fail(at + ".file", "expected a plain .glb file name");
      }
      auto& cached = meshes_[file];
      if (cached == nullptr) {
        std::vector<uint8_t> bytes;
        if (!loader_ || !loader_(file, bytes)) return Fail(at + ".file", "cannot read '" + file + "'");
        auto mesh = std::make_shared<Mesh>();
        std::string why;
        if (!LoadGlbMesh(bytes.data(), bytes.size(), *mesh, why)) return Fail(at + ".file", file + ": " + why);
        cached = std::move(mesh);
      }
      m.mesh = cached;
      t.models.push_back(std::move(m));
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
  std::map<std::string, std::shared_ptr<const Mesh>> meshes_;
};

}  // namespace

bool SceneTheme::Animated() const noexcept {
  return std::any_of(lights.begin(), lights.end(), [](const SceneThemeLight& l) { return l.motion.period_s > 0.0f; }) ||
         std::any_of(models.begin(), models.end(), [](const SceneThemeModel& m) {
           return m.spin.x != 0.0f || m.spin.y != 0.0f || m.spin.z != 0.0f;
         });
}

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
  out = std::move(t);
  return true;
}

bool SceneConsumes(const DrawCommand& cmd) noexcept {
  return cmd.kind == DrawOpKind::kDrawShadow ||
         ((cmd.kind == DrawOpKind::kFillRoundedRect || cmd.kind == DrawOpKind::kStrokeRoundedRect) &&
          cmd.layer != RenderLayer::kBackgroundArt);
}

bool BuildScene(const DisplayList& list, const SceneTheme& theme, float s, double elapsed_s, SceneFrame& out) {
  out = SceneFrame{};
  if (!(s > 0.0f) || list.canvas_w <= 0 || list.canvas_h <= 0) return false;
  Scene& sc = out.scene;
  sc.ambient = theme.ambient;
  sc.glare = theme.glare;

  RectF anchors[2];
  bool has[2] = {false, false};
  for (const DrawCommand& c : list.commands) {
    if (c.kind != DrawOpKind::kFillRoundedRect) continue;
    const bool panel = c.layer == RenderLayer::kPanelFill;
    if (!panel && c.layer != RenderLayer::kHighlight) continue;
    if (panel || c.selected) {
      anchors[panel ? 0 : 1] = c.rect;
      has[panel ? 0 : 1] = true;
    }
    const SceneSlot& slot = panel ? theme.panel : c.selected ? theme.selected : theme.item;
    if (!slot.enabled) continue;
    SceneElement e{};
    e.shape = slot.shape;
    e.rect = c.rect;
    e.corner = c.radius;
    e.elevation = slot.elevation * s;
    e.material = slot.material;
    e.material.thickness *= s;
    sc.elements.push_back(e);
  }

  auto place = [&](SceneAnchor a, float u, float v, float& x, float& y) {
    const size_t i = static_cast<size_t>(a);
    if (!has[i]) return false;
    x = anchors[i].left + anchors[i].Width() * u;
    y = anchors[i].top + anchors[i].Height() * v;
    return true;
  };
  for (const SceneThemeLight& l : theme.lights) {
    SceneLight o{};
    float u = l.u, v = l.v;
    if (l.motion.period_s > 0.0f) {
      const float wave = static_cast<float>(std::sin(std::fmod(elapsed_s / l.motion.period_s, 1.0) * 6.283185307179586));
      u += l.motion.amplitude_u * wave;
      v += l.motion.amplitude_v * wave;
    }
    if (!place(l.anchor, u, v, o.position.x, o.position.y)) continue;
    o.position.z = l.z * s;
    o.half_w = l.width * s * 0.5f;
    o.half_h = l.height * s * 0.5f;
    o.color = l.color;
    sc.lights.push_back(o);
  }
  for (const SceneThemeModel& m : theme.models) {
    SceneModel o{};
    if (!place(m.anchor, m.u, m.v, o.x, o.y)) continue;
    o.x += m.offset_x * s;
    o.y += m.offset_y * s;
    auto turn = [&](float base, float speed) {
      return static_cast<float>(std::fmod(base + static_cast<double>(speed) * elapsed_s, 6.283185307179586));
    };
    o.mesh = m.mesh;
    o.radius = m.size * s * 0.5f;
    o.rotation = Vec3{turn(m.rotation.x, m.spin.x), turn(m.rotation.y, m.spin.y), turn(m.rotation.z, m.spin.z)};
    o.behind = m.behind;
    sc.models.push_back(o);
  }

  // 画布外扩由投影与模型范围算出，不为具体主题写死
  RectF box{0.0f, 0.0f, static_cast<float>(list.canvas_w), static_cast<float>(list.canvas_h)};
  auto include = [&](float l, float t, float r, float b) {
    box = RectF{std::min(box.left, l), std::min(box.top, t), std::max(box.right, r), std::max(box.bottom, b)};
  };
  for (const SceneElement& e : sc.elements) {
    const float m = SceneElementMargin(e, sc.lights);
    include(e.rect.left - m, e.rect.top - m, e.rect.right + m, e.rect.bottom + m);
  }
  for (const SceneModel& m : sc.models) include(m.x - m.radius, m.y - m.radius, m.x + m.radius, m.y + m.radius);
  out.origin_x = static_cast<int>(std::ceil(-box.left));
  out.origin_y = static_cast<int>(std::ceil(-box.top));
  sc.width = out.origin_x + static_cast<int>(std::ceil(box.right));
  sc.height = out.origin_y + static_cast<int>(std::ceil(box.bottom));
  const float ox = static_cast<float>(out.origin_x), oy = static_cast<float>(out.origin_y);
  for (SceneElement& e : sc.elements) {
    e.rect = RectF{e.rect.left + ox, e.rect.top + oy, e.rect.right + ox, e.rect.bottom + oy};
  }
  for (SceneLight& l : sc.lights) {
    l.position.x += ox;
    l.position.y += oy;
  }
  for (SceneModel& m : sc.models) {
    m.x += ox;
    m.y += oy;
  }
  return true;
}

}  // namespace suzu::render
