#include "scene_parts_load.h"

#include <algorithm>
#include <initializer_list>

namespace suzu::render {
namespace {

using json::Value;
constexpr float kDeg = 3.14159265f / 180.0f;
constexpr size_t kMaxSprites = 12, kMaxFrames = 64, kMaxColors = 48, kMaxStates = 12, kMaxMoves = 32;
constexpr int kMaxSpriteWidth = 128, kMaxSpriteHeight = 64;

// 指向一个对象，记着它在文件里的位置
struct Node {
  const Value* v;
  std::string at;
  std::string& error;

  bool Fail(const std::string& what) const { return error = at + ": " + what, false; }
  bool Bad(const char* key, const std::string& what) const { return error = at + "." + key + ": " + what, false; }
  Node Child(const char* key) const { return Node{v->Find(key), at + "." + key, error}; }
  explicit operator bool() const noexcept { return v != nullptr; }

  bool Keys(std::initializer_list<const char*> allowed) const {
    if (!v->Is(Value::Kind::kObject)) return Fail("expected object");
    for (const auto& kv : v->object) {
      if (std::none_of(allowed.begin(), allowed.end(), [&](const char* k) { return kv.first == k; })) return Fail("unknown key '" + kv.first + "'");
    }
    return true;
  }
  bool Range(const Value& n, const char* key, float lo, float hi, float& out) const {
    if (!n.Is(Value::Kind::kNumber)) return Bad(key, "expected number");
    const float x = static_cast<float>(n.number);
    if (x < lo || x > hi) return Bad(key, "out of range [" + std::to_string(lo) + ", " + std::to_string(hi) + "]");
    return out = x, true;
  }
  bool Num(const char* key, float lo, float hi, float& out) const {
    const Value* n = v->Find(key);
    return n == nullptr || Range(*n, key, lo, hi, out);
  }
  bool List(const char* key, float lo, float hi, std::initializer_list<float*> out) const {
    const Value* n = v->Find(key);
    if (n == nullptr) return true;
    if (!n->Is(Value::Kind::kArray) || n->array.size() != out.size()) return Bad(key, "expected " + std::to_string(out.size()) + " numbers");
    size_t i = 0;
    for (float* o : out) {
      if (!Range(n->array[i++], key, lo, hi, *o)) return false;
    }
    return true;
  }
  bool Flag(const char* key, bool& out) const {
    const Value* n = v->Find(key);
    if (n == nullptr) return true;
    if (!n->Is(Value::Kind::kBool)) return Bad(key, "expected true or false");
    return out = n->boolean, true;
  }
  // 从几个词里选一个，写出它的序号
  bool Pick(const char* key, std::initializer_list<const char*> words, int& out) const {
    const Value* n = v->Find(key);
    if (n == nullptr) return true;
    std::string all;
    int i = 0;
    for (const char* w : words) {
      if (n->Is(Value::Kind::kString) && n->string == w) return out = i, true;
      all += (i++ > 0 ? ", '" : "'") + std::string(w) + "'";
    }
    return Bad(key, "expected " + all);
  }
  bool Color(const char* key, Rgba& out) const {
    const Value* n = v->Find(key);
    return n == nullptr || Hex(*n, key, out);
  }
  bool Hex(const Value& n, const char* key, Rgba& out) const {
    const std::string& s = n.string;
    if (!n.Is(Value::Kind::kString) || s.size() != 7 || s[0] != '#' || s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) return Bad(key, "expected \"#RRGGBB\"");
    return out = Rgba::FromHexRgb(static_cast<uint32_t>(std::stoul(s.substr(1), nullptr, 16))), true;
  }
};

bool Shape(const Node& n, Vec3& squash, float& bend_x, float& bend_z) {
  return n.List("squash", 0.05f, 3, {&squash.x, &squash.y, &squash.z}) && n.List("bend", -180, 180, {&bend_x, &bend_z}) && (bend_x *= kDeg, bend_z *= kDeg, true);
}

// 样子里的几个键，动作和选中共用
bool Pose(const Node& n, ScenePose& p) {
  Vec3 turn{};
  if (!n.List("move", -100, 100, {&p.dx, &p.dy}) || !n.List("turn", -360, 360, {&turn.x, &turn.y, &turn.z}) || !n.Num("scale", 0, 3, p.scale) ||
      !n.Num("bright", 0, 4, p.bright) || !n.Num("opacity", 0, 1, p.opacity)) return false;
  p.turn = Vec3{turn.x * kDeg, turn.y * kDeg, turn.z * kDeg};
  if (!Shape(n, p.squash, p.bend_x, p.bend_z)) return false;
  Rgba c{255, 255, 255, 255};
  if (!n.Color("tint", c)) return false;
  p.tint = ToLinear(c);
  if (const Node g = n.Child("glow")) {
    float k = 1.0f;
    c = Rgba{255, 255, 255, 255};
    if (!g.Keys({"color", "intensity"}) || !g.Color("color", c) || !g.Num("intensity", 0, 20, k)) return false;
    const LinearColor l = ToLinear(c);
    p.glow = LinearColor{l.r * k, l.g * k, l.b * k};
  }
  return true;
}

bool Feel(const Node& n, SceneSelectFeel& out) {
  int i = static_cast<int>(out);
  if (!n.Pick("feel", {"smooth", "bounce", "snappy"}, i)) return false;
  return out = static_cast<SceneSelectFeel>(i), true;
}

bool Act(const Node& n, SceneAction& a) {
  a.on = true;
  return n.Keys({"move", "turn", "scale", "squash", "bend", "bright", "opacity", "tint", "glow", "rise", "fall", "delay", "stagger", "directional", "feel"}) && Pose(n, a.pose) &&
         n.Num("rise", 0, 2, a.rise) && n.Num("fall", 0.01f, 3, a.fall) && n.Num("delay", 0, 2, a.delay) && n.Num("stagger", 0, 0.5f, a.stagger) &&
         n.Flag("directional", a.directional) && Feel(n, a.feel);
}

bool Route(const Node& n, SceneRoute& r) {
  int along = 1;
  if (!n.Keys({"along", "period", "back", "flip", "inset", "start"}) || !n.Pick("along", {"none", "top", "bottom", "left", "right", "around"}, along) ||
      !n.Num("period", 0, 600, r.period_s) || !n.Flag("back", r.back) || !n.Flag("flip", r.flip) || !n.Num("inset", -100, 200, r.inset) || !n.Num("start", 0, 1, r.start)) return false;
  if (r.period_s > 0.0f && r.period_s < 0.5f) return n.Bad("period", "at least 0.5, or 0 to stand still");
  return r.along = static_cast<SceneRoute::Along>(along), true;
}

bool Stretch(const Node& n, SceneStretch& p) {
  int axis = 0, middle = 0;
  if (!n.Keys({"axis", "fit", "pad", "cut_x", "cut_y", "middle"}) || !n.Pick("axis", {"x", "y", "both"}, axis) || !n.Pick("middle", {"stretch", "repeat"}, middle) ||
      !n.List("fit", 0, 4, {&p.fit_x, &p.fit_y}) || !n.List("pad", -100, 200, {&p.pad_x, &p.pad_y}) || !n.List("cut_x", 0, 1, {&p.cut_x[0], &p.cut_x[1]}) ||
      !n.List("cut_y", 0, 1, {&p.cut_y[0], &p.cut_y[1]})) return false;
  if (p.cut_x[0] > p.cut_x[1]) return n.Bad("cut_x", "expected ascending numbers");
  if (p.cut_y[0] > p.cut_y[1]) return n.Bad("cut_y", "expected ascending numbers");
  p.x = axis != 1, p.y = axis != 0, p.repeat = middle == 1;
  return true;
}

bool Motion(const Node& n, SceneMotion& m) {
  return n.Keys({"amplitude", "period", "phase", "z", "phase_z"}) && n.List("amplitude", -400, 400, {&m.x, &m.y}) && n.Num("period", 0.5f, 600, m.period_s) &&
         n.List("phase", -360, 360, {&m.phase_x, &m.phase_y}) && n.Num("z", -kMaxDepth, kMaxDepth, m.z) && n.Num("phase_z", -360, 360, m.phase_z) &&
         (m.phase_x *= kDeg, m.phase_y *= kDeg, m.phase_z *= kDeg, true);
}

// 一帧是几行字，每个字是 palette 里的一种颜色，空格和句点为透明
bool Art(const Node& n, SpriteArt& art) {
  const Value* palette = n.v->Find("palette");
  if (palette == nullptr || !palette->Is(Value::Kind::kObject) || palette->object.empty() || palette->object.size() > kMaxColors) return n.Bad("palette", "expected 1 to 48 colors");
  std::string keys;
  art.palette.assign(1, Rgba{0, 0, 0, 0});
  for (const auto& kv : palette->object) {
    if (kv.first.size() != 1 || kv.first == " " || kv.first == ".") return n.Bad("palette", "keys are single characters other than space and '.'");
    Rgba c{};
    if (!n.Hex(kv.second, "palette", c)) return false;
    keys += kv.first, art.palette.push_back(c);
  }
  const Value *frames = n.v->Find("frames"), *rows = n.v->Find("rows");
  if ((frames == nullptr) == (rows == nullptr)) return n.Fail("needs either 'rows' or 'frames'");
  if (frames != nullptr && (!frames->Is(Value::Kind::kArray) || frames->array.empty() || frames->array.size() > kMaxFrames)) return n.Bad("frames", "expected 1 to 64 frames");
  const size_t count = frames != nullptr ? frames->array.size() : 1;
  const char* key = frames != nullptr ? "frames" : "rows";
  for (size_t f = 0; f < count; ++f) {
    const Value& all = frames != nullptr ? frames->array[f] : *rows;
    if (!all.Is(Value::Kind::kArray) || all.array.empty() || all.array.size() > static_cast<size_t>(kMaxSpriteHeight)) return n.Bad(key, "expected 1 to 64 rows");
    if (f == 0) {
      art.height = static_cast<int>(all.array.size());
      for (const Value& row : all.array) art.width = std::max(art.width, static_cast<int>(row.string.size()));
      if (art.width < 1 || art.width > kMaxSpriteWidth) return n.Bad(key, "expected 1 to 128 columns");
    }
    if (static_cast<int>(all.array.size()) != art.height) return n.Bad(key, "every frame needs the same number of rows");
    std::vector<uint8_t> cells(static_cast<size_t>(art.width) * static_cast<size_t>(art.height), 0);
    for (size_t y = 0; y < all.array.size(); ++y) {
      const Value& row = all.array[y];
      if (!row.Is(Value::Kind::kString) || row.string.size() > static_cast<size_t>(art.width)) return n.Bad(key, "every frame needs the same width");
      for (size_t x = 0; x < row.string.size(); ++x) {
        if (row.string[x] == ' ' || row.string[x] == '.') continue;
        const size_t i = keys.find(row.string[x]);
        if (i == std::string::npos) return n.Bad(key, std::string("'") + row.string[x] + "' is not in palette");
        cells[y * static_cast<size_t>(art.width) + x] = static_cast<uint8_t>(i + 1);
      }
    }
    art.frames.push_back(std::move(cells));
  }
  return true;
}

}  // namespace

bool LoadSceneAnchor(const Value& part, const std::string& at, bool each, SceneAnchor& out, std::string& error) {
  const Node n{&part, at, error};
  int i = static_cast<int>(out);
  if (!n.Pick("anchor", {"panel", "selected", "item", "pager", "header"}, i)) return false;
  out = static_cast<SceneAnchor>(i);
  return each || out != SceneAnchor::kItem || n.Bad("anchor", "lights cannot use 'item'");
}

bool LoadPartProps(const Value& part, const std::string& at, ScenePartProps& out, std::string& error) {
  const Node n{&part, at, error};
  if (!n.Pick("when", {"always", "horizontal", "vertical"}, out.when) || !n.Num("ease", 0, 2, out.ease) || !n.Num("follow", 0, 2, out.follow)) return false;
  if (const Node s = n.Child("selected")) {
    out.has_selected = true;
    if (!s.Keys({"move", "turn", "scale", "squash", "bend", "bright", "opacity", "tint", "glow"}) || !Pose(s, out.selected)) return false;
  }
  if (const Node on = n.Child("on")) {
    if (!on.Keys({"appear", "select", "page"})) return false;
    size_t i = 0;
    for (const char* key : {"appear", "select", "page"}) {
      const Node a = on.Child(key);
      if (a && !Act(a, out.actions[i])) return false;
      ++i;
    }
  }
  if (const Node r = n.Child("route"); r && !Route(r, out.route)) return false;
  if (const Node s = n.Child("stretch"); s && !Stretch(s, out.stretch)) return false;
  return true;
}

bool LoadPartStates(const Value& part, const std::string& at, size_t frames, ScenePartProps& out, std::string& error) {
  const Node own{&part, at, error};
  const Value *states = part.Find("states"), *next = part.Find("next");
  if (states == nullptr) return next == nullptr || own.Bad("next", "needs 'states'");
  if (!states->Is(Value::Kind::kArray) || states->array.empty() || states->array.size() > kMaxStates) return own.Bad("states", "expected 1 to 12 states");
  const auto find = [&](const std::string& name) {
    const auto it = std::find_if(out.states.begin(), out.states.end(), [&](const ScenePartState& s) { return s.name == name; });
    return it == out.states.end() ? -1 : static_cast<int>(it - out.states.begin());
  };
  for (size_t i = 0; i < states->array.size(); ++i) {
    const Node n{&states->array[i], at + ".states[" + std::to_string(i) + "]", error};
    ScenePartState s;
    if (!n.Keys({"name", "move", "turn", "scale", "squash", "bend", "bright", "opacity", "tint", "glow", "ease", "feel", "frames", "fps", "loop"})) return false;
    const Value *name = n.v->Find("name"), *list = n.v->Find("frames");
    if (name == nullptr || !name->Is(Value::Kind::kString) || name->string.empty()) return n.Bad("name", "expected a non-empty string");
    if (find(name->string) >= 0) return n.Bad("name", "'" + name->string + "' is used twice");
    if (frames == 0 && (list != nullptr || n.v->Find("fps") != nullptr || n.v->Find("loop") != nullptr)) return n.Fail("'frames', 'fps' and 'loop' are for sprites only");
    if (!Pose(n, s.pose) || !n.Num("ease", 0, 5, s.ease) || !Feel(n, s.feel) || !n.Num("fps", 0, 30, s.fps) || !n.Flag("loop", s.loop)) return false;
    if (list != nullptr) {
      if (!list->Is(Value::Kind::kArray) || list->array.empty() || list->array.size() > kMaxFrames) return n.Bad("frames", "expected 1 to 64 frame numbers, counting from 0");
      for (const Value& f : list->array) {
        if (!f.Is(Value::Kind::kNumber) || f.number < 0 || f.number >= static_cast<double>(frames) || f.number != static_cast<double>(static_cast<int>(f.number))) {
          return n.Bad("frames", "expected whole numbers from 0 to " + std::to_string(frames - 1));
        }
        s.frames.push_back(static_cast<int>(f.number));
      }
    }
    s.name = name->string;
    out.states.push_back(std::move(s));
  }
  if (next == nullptr) return true;
  if (!next->Is(Value::Kind::kArray) || next->array.size() > kMaxMoves) return own.Bad("next", "expected at most 32 entries");
  for (size_t i = 0; i < next->array.size(); ++i) {
    const Node n{&next->array[i], at + ".next[" + std::to_string(i) + "]", error};
    if (!n.Keys({"from", "on", "after", "to"})) return false;
    SceneStateMove m;
    const auto state = [&](const char* key, int& to) {
      const Value* v = n.v->Find(key);
      if (v == nullptr) return true;
      to = v->Is(Value::Kind::kString) ? find(v->string) : -1;
      return to >= 0 || n.Bad(key, "expected the name of a state");
    };
    m.to = -1;
    if (!state("from", m.from) || !state("to", m.to)) return false;
    if (m.to < 0) return n.Fail("needs 'to'");
    const bool on = n.v->Find("on") != nullptr, after = n.v->Find("after") != nullptr;
    if (on == after) return n.Fail("needs either 'on' or 'after'");
    int cue = static_cast<int>(SceneCue::kAfter);
    if (!n.Pick("on", {"appear", "select", "leave", "page", "type", "end"}, cue) || !n.Num("after", 0.05f, 600, m.after)) return false;
    m.cue = static_cast<SceneCue>(cue);
    out.moves.push_back(m);
  }
  return true;
}

bool LoadModelShape(const Value& part, const std::string& at, SceneThemeModel& m, std::string& error) {
  const Node n{&part, at, error};
  return Shape(n, m.squash, m.bend_x, m.bend_z) && n.Num("perspective", 0, 1, m.perspective);
}

bool LoadModelRefract(const Value& part, const std::string& at, SceneRefract& out, std::string& error) {
  const Node n = Node{&part, at, error}.Child("refract");
  if (!n) return true;
  Rgba tint{};
  if (!n.Keys({"amount", "ior", "dispersion", "tint", "density"}) || !n.Num("amount", 0, 1, out.amount) || !n.Num("ior", 1, 2.5f, out.ior) ||
      !n.Num("dispersion", 0, 1, out.dispersion) || !n.Num("density", 0, 4, out.density) || !n.Color("tint", tint)) return false;
  out.on = true;
  if (n.v->Find("tint") != nullptr) out.tinted = true, out.tint = ToLinear(tint);
  return true;
}

bool LoadSurfaceFx(const Value& slot, const std::string& at, SceneThemeSurfaceFx& out, std::string& error) {
  const Node n = Node{&slot, at, error}.Child("surface");
  if (!n) return true;
  if (!n.Keys({"lines", "noise", "sweep"})) return false;
  SceneSurfaceFx& o = out.look;
  if (const Node l = n.Child("lines")) {
    o.line_spacing = 3.0f, o.line_strength = 0.2f;
    if (!l.Keys({"spacing", "width", "strength", "color", "speed"}) || !l.Num("spacing", 1, 40, o.line_spacing) || !l.Num("width", 0.25f, 20, o.line_width) ||
        !l.Num("strength", 0, 1, o.line_strength) || !l.Color("color", o.line_color) || !l.Num("speed", -200, 200, out.line_speed)) return false;
  }
  if (const Node l = n.Child("noise")) {
    o.noise = 0.1f;
    if (!l.Keys({"strength", "size", "rate"}) || !l.Num("strength", 0, 1, o.noise) || !l.Num("size", 0.5f, 10, o.noise_size) || !l.Num("rate", 0, 30, out.noise_rate)) return false;
  }
  if (const Node l = n.Child("sweep")) {
    o.sweep = 0.25f;
    float deg = 0.0f;
    if (!l.Keys({"strength", "width", "angle", "color", "period", "at"}) || !l.Num("strength", 0, 1, o.sweep) || !l.Num("width", 0.02f, 2, o.sweep_width) ||
        !l.Num("angle", -360, 360, deg) || !l.Color("color", o.sweep_color) || !l.Num("period", 0, 600, out.sweep_period) || !l.Num("at", 0, 1, o.sweep_at)) return false;
    if (out.sweep_period > 0.0f && out.sweep_period < 0.5f) return l.Bad("period", "at least 0.5, or 0 to stand still");
    o.sweep_angle = deg * kDeg;
  }
  return true;
}

bool LoadSceneGroups(const Value& root, std::string& error) {
  const Value* groups = root.Find("groups");
  std::vector<std::string> names;
  if (groups != nullptr) {
    if (!groups->Is(Value::Kind::kArray) || groups->array.size() > 32) return error = "groups: expected at most 32 names", false;
    for (const Value& g : groups->array) {
      if (!g.Is(Value::Kind::kString) || g.string.empty() || std::find(names.begin(), names.end(), g.string) != names.end()) return error = "groups: expected different names", false;
      names.push_back(g.string);
    }
  }
  for (const char* list : {"lights", "models", "rings", "halos", "sprites", "particles"}) {
    const Value* all = root.Find(list);
    for (size_t i = 0; all != nullptr && i < all->array.size(); ++i) {
      const Value* g = all->array[i].Find("group");
      if (g != nullptr && (!g->Is(Value::Kind::kString) || std::find(names.begin(), names.end(), g->string) == names.end())) {
        return error = std::string(list) + "[" + std::to_string(i) + "].group: not listed in groups", false;
      }
    }
  }
  return true;
}

bool LoadSceneSprites(const Value& root, SceneTheme& theme, std::string& error) {
  const Value* all = root.Find("sprites");
  if (all == nullptr) return true;
  if (!all->Is(Value::Kind::kArray) || all->array.size() > kMaxSprites) return error = "sprites: expected at most 12 entries", false;
  for (size_t i = 0; i < all->array.size(); ++i) {
    const Node n{&all->array[i], "sprites[" + std::to_string(i) + "]", error};
    SceneThemeSprite m{};
    bool hidden = false;
    if (!n.Keys({"name", "hidden", "group", "anchor", "position", "offset", "unit", "palette", "rows", "frames", "fps", "opacity", "bloom", "z", "motion", "when", "selected", "ease", "follow", "on",
                 "route", "stretch", "states", "next"})) return false;
    auto art = std::make_shared<SpriteArt>();
    if (const Value* name = n.v->Find("name"); name != nullptr && !name->Is(Value::Kind::kString)) return n.Bad("name", "expected string");
    if (!n.Flag("hidden", hidden) || !LoadSceneAnchor(*n.v, n.at, true, m.anchor, error) || !n.List("position", -1, 2, {&m.u, &m.v}) || !n.List("offset", -200, 200, {&m.offset_x, &m.offset_y}) ||
        !n.Num("unit", 0.25f, 20, m.unit) || !n.Num("fps", 0, 30, m.fps) || !n.Num("opacity", 0, 1, m.opacity) || !n.Num("bloom", 0, 8, m.bloom) ||
        !n.Num("z", -kMaxDepth, kMaxDepth, m.z) || !LoadPartProps(*n.v, n.at, m.props, error) || !Art(n, *art) ||
        !LoadPartStates(*n.v, n.at, art->frames.size(), m.props, error)) return false;
    if (const Node w = n.Child("motion"); w && !Motion(w, m.motion)) return false;
    m.art = std::move(art);
    m.source = static_cast<int>(i);
    if (!hidden) theme.sprites.push_back(std::move(m));
  }
  return true;
}

bool LoadSceneParticles(const Value& root, SceneTheme& theme, std::string& error) {
  const Value* all = root.Find("particles");
  if (all == nullptr) return true;
  if (!all->Is(Value::Kind::kArray) || all->array.size() > kMaxParticleParts) return error = "particles: expected at most 6 entries", false;
  for (size_t i = 0; i < all->array.size(); ++i) {
    const Node n{&all->array[i], "particles[" + std::to_string(i) + "]", error};
    SceneThemeParticles m{};
    bool hidden = false;
    int shape = 0, from = 0, side = 5;
    float seed = 1.0f, direction = -90.0f, spread = 360.0f;
    std::array<float, 2> spin{};
    if (!n.Keys({"name", "hidden", "group", "anchor", "when", "z", "seed", "shape", "palette", "rows", "frames", "fps", "from", "side", "outward", "position", "offset", "span", "rate", "burst", "life", "speed",
                 "direction", "spread", "gravity", "drag", "sway", "size", "scale", "colors", "stops", "vary", "opacity", "fade", "twinkle", "spin", "tumble", "trail", "soft", "hollow", "bloom", "clear_text"})) return false;
    if (const Value* name = n.v->Find("name"); name != nullptr && !name->Is(Value::Kind::kString)) return n.Bad("name", "expected string");
    if (!n.Flag("hidden", hidden) || !n.Pick("when", {"always", "horizontal", "vertical"}, m.when) || !n.Num("z", -kMaxDepth, kMaxDepth, m.z) || !n.Num("seed", 0, 1000000, seed) ||
        !LoadSceneAnchor(*n.v, n.at, true, m.anchor, error) || !n.Pick("shape", {"dot", "square", "spark", "star", "petal", "picture"}, shape) || !n.Num("fps", 0, 30, m.fps) ||
        !n.Pick("from", {"point", "span", "edge"}, from) || !n.Pick("side", {"none", "top", "bottom", "left", "right", "around"}, side) || !n.Flag("outward", m.outward) ||
        !n.List("position", -1, 2, {&m.u, &m.v}) || !n.List("offset", -200, 200, {&m.offset_x, &m.offset_y}) || !n.List("span", 0, 2, {&m.span_u, &m.span_v}) || !n.Num("rate", 0, kMaxParticleRate, m.rate) ||
        !n.List("life", 0.05f, 12, {&m.life[0], &m.life[1]}) || !n.List("speed", 0, 800, {&m.speed[0], &m.speed[1]}) || !n.Num("direction", -360, 360, direction) || !n.Num("spread", 0, 360, spread) ||
        !n.Num("gravity", -1000, 1000, m.gravity) || !n.Num("drag", 0, 12, m.drag) || !n.List("size", 0.5f, 40, {&m.size[0], &m.size[1]}) || !n.List("scale", 0, 4, {&m.scale[0], &m.scale[1]}) ||
        !n.Flag("vary", m.vary) || !n.Num("opacity", 0, 1, m.opacity) || !n.List("fade", 0, 1, {&m.fade[0], &m.fade[1]}) || !n.Num("twinkle", 0, 1, m.twinkle) ||
        !n.List("spin", -1440, 1440, {&spin[0], &spin[1]}) || !n.Num("tumble", 0, 4, m.tumble) || !n.Num("trail", 0, 0.3f, m.trail) || !n.Num("soft", 0, 1, m.soft) || !n.Num("hollow", 0, 1, m.hollow) ||
        !n.Num("bloom", 0, 8, m.bloom) || !n.Num("clear_text", 0, 1, m.clear_text)) return false;
    if (m.anchor == SceneAnchor::kItem) return n.Bad("anchor", "particles cannot use 'item'");
    if (side == 0) return n.Bad("side", "expected 'top', 'bottom', 'left', 'right' or 'around'");
    if (const Node b = n.Child("burst")) {
      if (!b.Keys({"appear", "select", "page", "type", "over"}) || !b.Num("over", 0, 3, m.over)) return false;
      size_t at = 0;
      for (const char* key : {"appear", "select", "page", "type"}) if (!b.Num(key, 0, kMaxParticleBurst, m.burst[at++])) return false;
    }
    if (const Node w = n.Child("sway")) {
      if (!w.Keys({"amplitude", "period"}) || !w.Num("amplitude", 0, 60, m.sway) || !w.Num("period", 0.2f, 20, m.sway_period)) return false;
    }
    const Value *colors = n.v->Find("colors"), *stops = n.v->Find("stops");
    if (colors != nullptr) {
      if (!colors->Is(Value::Kind::kArray) || colors->array.empty() || colors->array.size() > m.colors.color.size()) return n.Bad("colors", "expected 1 to 4 colors");
      for (const Value& c : colors->array) {
        const size_t at = static_cast<size_t>(m.colors.count++);
        if (!n.Hex(c, "colors", m.colors.color[at])) return false;
        m.colors.at[at] = colors->array.size() > 1 ? static_cast<float>(at) / static_cast<float>(colors->array.size() - 1) : 0.0f;
      }
    }
    if (stops != nullptr) {
      if (colors == nullptr || !stops->Is(Value::Kind::kArray) || stops->array.size() != colors->array.size()) return n.Bad("stops", "expected one number for each color");
      for (size_t at = 0; at < stops->array.size(); ++at) {
        if (!n.Range(stops->array[at], "stops", at > 0 ? m.colors.at[at - 1] : 0.0f, 1, m.colors.at[at])) return false;
      }
    }
    m.shape = static_cast<ParticleShape>(shape), m.from = static_cast<ParticleFrom>(from), m.side = static_cast<SceneRoute::Along>(side);
    if (m.shape == ParticleShape::kPicture) {
      auto art = std::make_shared<SpriteArt>();
      if (!Art(n, *art)) return false;
      m.art = std::move(art);
    } else if (m.colors.count == 0) {
      m.colors.count = 1, m.colors.color[0] = Rgba{255, 255, 255, 255};
    }
    for (auto* range : {&m.life, &m.speed, &m.size}) if ((*range)[0] > (*range)[1]) std::swap((*range)[0], (*range)[1]);
    m.seed = static_cast<int>(seed), m.direction = direction * kDeg, m.spread = spread * kDeg, m.spin = {spin[0] * kDeg, spin[1] * kDeg};
    m.source = static_cast<int>(i);
    m.Measure();
    if (!hidden) theme.particles.push_back(std::move(m));
  }
  return true;
}

bool LoadScenePixelate(const Value& root, SceneTheme& theme, std::string& error) {
  const Node n{root.Find("pixelate"), "pixelate", error};
  if (!n) return true;
  float levels = 8.0f;
  theme.pixel_cell = 2.0f;
  if (!n.Keys({"cell", "levels", "text"}) || !n.Num("cell", 0.5f, 12, theme.pixel_cell) || !n.Num("levels", 2, 64, levels) || !n.Num("text", 0, 32, theme.pixel_text)) return false;
  if (theme.pixel_text > 0.0f && theme.pixel_text < 8.0f) theme.pixel_text = 12.0f;  // 少于 8 格认不出字
  return theme.pixel_levels = static_cast<int>(levels), true;
}

bool LoadSceneHdr(const Value& root, SceneTheme& theme, std::string& error) {
  const Node n{root.Find("hdr"), "hdr", error};
  if (!n) return true;
  theme.linear = true, theme.hdr = 0.5f;
  return n.Keys({"strength"}) && n.Num("strength", 0, 1, theme.hdr);
}

}  // namespace suzu::render
