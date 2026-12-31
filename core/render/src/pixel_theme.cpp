// 读主题里的 pixel 与 layout 两段
#include "pixel_theme.h"

#include <algorithm>
#include <cstdlib>
#include <initializer_list>
#include <map>

namespace suzu::render {
namespace {

using json::Value;
using Kind = Value::Kind;

constexpr size_t kMaxRamps = 8, kMaxParts = 48, kMaxPoints = 12, kMaxRows = 48, kMaxColumns = 64, kMaxKeys = 32;

class Reader {
 public:
  explicit Reader(std::string& error) : error_(error) {}

  bool Theme(const Value& v, PixelTheme& t) {
    if (!Keys(v, "pixel", {"cell", "ramps", "vessel", "sky", "halo", "pour", "parts"}) || !Num(v, "pixel", "cell", 1, 6, t.cell) ||
        !Num(v, "pixel", "sky", 0, 4, t.sky) || !Ramps(v, t)) {
      return false;
    }
    const Value* vessel = v.Find("vessel");
    if (vessel == nullptr) return Fail("pixel", "missing 'vessel'");
    if (!Keys(*vessel, "pixel.vessel", {"wall", "liquid", "cap", "power", "depth", "etch"}) || !Ramp(*vessel, "pixel.vessel", "wall", t.wall) ||
        !Ramp(*vessel, "pixel.vessel", "liquid", t.liquid) || !Ramp(*vessel, "pixel.vessel", "cap", t.cap) ||
        !Num(*vessel, "pixel.vessel", "power", 0, 12, t.fill_power) ||
        !Num(*vessel, "pixel.vessel", "depth", 0, 5, t.depth) || !Num(*vessel, "pixel.vessel", "etch", 0, 1, t.etch)) {
      return false;
    }
    if (const Value* halo = v.Find("halo")) {
      if (!Keys(*halo, "pixel.halo", {"color", "opacity"}) || !Color(halo->Find("color"), "pixel.halo.color", t.halo) ||
          !Num(*halo, "pixel.halo", "opacity", 0, 1, t.halo_opacity)) {
        return false;
      }
    }
    if (const Value* pour = v.Find("pour")) {
      if (!Keys(*pour, "pixel.pour", {"rise", "flow", "drain", "linger", "stir", "calm"}) || !Num(*pour, "pixel.pour", "rise", 0.05f, 3, t.pour.rise) ||
          !Num(*pour, "pixel.pour", "flow", 0.05f, 3, t.pour.flow) || !Num(*pour, "pixel.pour", "drain", 0.05f, 3, t.pour.drain) ||
          !Num(*pour, "pixel.pour", "linger", 0.05f, 5, t.pour.linger) || !Num(*pour, "pixel.pour", "stir", 0, 2, t.pour.stir) ||
          !Num(*pour, "pixel.pour", "calm", 0.05f, 5, t.pour.calm)) {
        return false;
      }
    }
    const Value* parts = v.Find("parts");
    if (parts == nullptr) return true;
    if (!parts->Is(Kind::kArray) || parts->array.size() > kMaxParts) return Fail("pixel.parts", "expected at most 48 entries");
    for (size_t i = 0; i < parts->array.size(); ++i) {
      PixelPart p;
      if (!Part(parts->array[i], "pixel.parts[" + std::to_string(i) + "]", p)) return false;
      t.parts.push_back(std::move(p));
    }
    return true;
  }

  bool Layout(const Value& v, SceneLayout& l) {
    return Keys(v, "layout", {"item_gap", "item_height", "item_padding", "row_gap", "column_gap", "pager_shift", "compact"}) &&
           Num(v, "layout", "item_gap", 0, 40, l.item_gap) && Num(v, "layout", "item_height", 0, 80, l.item_height) &&
           Num(v, "layout", "item_padding", 0, 40, l.item_padding) && Num(v, "layout", "row_gap", 0, 60, l.row_gap) &&
           Num(v, "layout", "column_gap", 0, 60, l.column_gap) && Num(v, "layout", "pager_shift", 0, 40, l.pager_shift) && Num(v, "layout", "compact", 0, 1, l.compact);
  }

 private:
  bool Fail(const std::string& where, const std::string& what) {
    error_ = where + ": " + what;
    return false;
  }
  bool Keys(const Value& v, const std::string& where, std::initializer_list<const char*> allowed) {
    if (!v.Is(Kind::kObject)) return Fail(where, "expected object");
    for (const auto& kv : v.object) {
      if (std::none_of(allowed.begin(), allowed.end(), [&](const char* k) { return kv.first == k; })) {
        return Fail(where, "unknown key '" + kv.first + "'");
      }
    }
    return true;
  }
  bool Range(const Value& v, const std::string& where, float lo, float hi, float& out) {
    if (!v.Is(Kind::kNumber)) return Fail(where, "expected number");
    const float n = static_cast<float>(v.number);
    if (!(n >= lo && n <= hi)) return Fail(where, "out of range [" + std::to_string(lo) + ", " + std::to_string(hi) + "]");
    out = n;
    return true;
  }
  bool Num(const Value& o, const std::string& where, const char* key, float lo, float hi, float& out) {
    const Value* v = o.Find(key);
    return v == nullptr || Range(*v, where + "." + key, lo, hi, out);
  }
  bool Int(const Value& o, const std::string& where, const char* key, int lo, int hi, int& out) {
    float n = static_cast<float>(out);
    if (!Num(o, where, key, static_cast<float>(lo), static_cast<float>(hi), n)) return false;
    if (n != static_cast<float>(static_cast<int>(n))) return Fail(where + "." + key, "expected whole number");
    out = static_cast<int>(n);
    return true;
  }
  bool Flag(const Value& o, const std::string& where, const char* key, bool& out) {
    const Value* v = o.Find(key);
    if (v == nullptr) return true;
    if (!v->Is(Kind::kBool)) return Fail(where + "." + key, "expected true or false");
    out = v->boolean;
    return true;
  }
  bool Color(const Value* v, const std::string& where, Rgba& out) {
    if (v == nullptr || !v->Is(Kind::kString) || v->string.size() != 7 || v->string[0] != '#' ||
        v->string.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) {
      return Fail(where, "expected \"#RRGGBB\"");
    }
    out = Rgba::FromHexRgb(static_cast<uint32_t>(std::stoul(v->string.substr(1), nullptr, 16)));
    return true;
  }
  template <typename E>
  bool Choice(const Value& o, const std::string& where, const char* key, std::initializer_list<std::pair<const char*, E>> all, E& out,
              bool required = false) {
    const Value* v = o.Find(key);
    if (v == nullptr) return !required || Fail(where, std::string("missing '") + key + "'");
    for (const auto& [name, value] : all) {
      if (v->Is(Kind::kString) && v->string == name) {
        out = value;
        return true;
      }
    }
    return Fail(where + "." + key, "unknown value");
  }

  bool Ramps(const Value& v, PixelTheme& t) {
    const Value* all = v.Find("ramps");
    if (all == nullptr || !all->Is(Kind::kObject) || all->object.empty() || all->object.size() > kMaxRamps) {
      return Fail("pixel.ramps", "expected 1 to 8 ramps");
    }
    for (const auto& [name, r] : all->object) {
      const std::string at = "pixel.ramps." + name;
      PixelRamp o;
      o.name = name;
      if (!Keys(r, at, {"colors", "shine", "sharp", "dither", "through"}) || !Num(r, at, "shine", 0, 8, o.shine) ||
          !Num(r, at, "dither", 0, 1, o.dither) || !Int(r, at, "sharp", 1, 64, o.sharp) || !Flag(r, at, "through", o.through)) {
        return false;
      }
      if ((o.sharp & (o.sharp - 1)) != 0) return Fail(at + ".sharp", "expected a power of two");
      const Value* c = r.Find("colors");
      if (c == nullptr || !c->Is(Kind::kArray) || c->array.size() != o.colors.size()) return Fail(at + ".colors", "expected 8 colors");
      for (size_t i = 0; i < o.colors.size(); ++i) {
        if (!Color(&c->array[i], at + ".colors", o.colors[i])) return false;
      }
      ramps_[name] = static_cast<int>(t.ramps.size());
      t.ramps.push_back(std::move(o));
    }
    return true;
  }

  bool Ramp(const Value& o, const std::string& where, const char* key, int& out) {
    const Value* v = o.Find(key);
    if (v == nullptr || !v->Is(Kind::kString)) return Fail(where, std::string("missing '") + key + "'");
    const auto it = ramps_.find(v->string);
    if (it == ramps_.end()) return Fail(where + "." + key, "undefined ramp '" + v->string + "'");
    out = it->second;
    return true;
  }

  static bool Whole(const std::string& s, int& out) {
    if (s.empty() || s.size() > 3) return false;
    char* end = nullptr;
    out = static_cast<int>(std::strtol(s.c_str(), &end, 10));
    return *end == 0;
  }

  // ["gap:-1 under", dx, dy]，cell 写成 "cell:2:0.7"
  bool Point(const Value& v, const std::string& where, PixelPoint& p) {
    if (!v.Is(Kind::kArray) || v.array.size() != 3 || !v.array[0].Is(Kind::kString)) return Fail(where, "expected [anchor, x, y]");
    if (!Range(v.array[1], where, -200, 200, p.dx) || !Range(v.array[2], where, -200, 200, p.dy)) return false;
    std::string text = v.array[0].string;
    bool placed = false;
    while (!text.empty()) {
      const size_t space = text.find(' ');
      const std::string word = text.substr(0, space);
      text = space == std::string::npos ? "" : text.substr(space + 1);
      const size_t colon = word.find(':');
      const std::string head = word.substr(0, colon);
      const std::string rest = colon == std::string::npos ? "" : word.substr(colon + 1);
      if (word == "over") {
        p.y = PixelPoint::Y::kOver;
      } else if (word == "under") {
        p.y = PixelPoint::Y::kUnder;
      } else if (head == "row") {
        p.own = false;
        if (!Whole(rest, p.row)) return Fail(where, "bad row in anchor");
      } else {
        placed = true;
        if (word == "first") p.x = PixelPoint::X::kFirst;
        else if (word == "last") p.x = PixelPoint::X::kLast;
        else if (word == "end") p.x = PixelPoint::X::kEnd;
        else if (head == "gap") {
          p.x = PixelPoint::X::kGap;
          if (!Whole(rest, p.index)) return Fail(where, "bad gap in anchor");
        } else if (word == "joint") {
          p.x = PixelPoint::X::kGap;
          p.index = kOwnJoint;
        } else if (head == "cell") {
          p.x = PixelPoint::X::kCell;
          const size_t second = rest.find(':');
          if (!Whole(rest.substr(0, second), p.index)) return Fail(where, "bad cell in anchor");
          p.u = second == std::string::npos ? 0.5f : std::strtof(rest.c_str() + second + 1, nullptr);
          if (!(p.u >= 0.0f && p.u <= 1.0f)) return Fail(where, "cell position must be 0 to 1");
        } else {
          return Fail(where, "unknown anchor '" + word + "'");
        }
      }
    }
    return placed || Fail(where, "missing anchor");
  }

  bool Part(const Value& v, const std::string& at, PixelPart& p) {
    using K = PixelPart::Kind;
    using E = PixelPart::Each;
    using W = PixelPart::When;
    if (!Keys(v, at, {"kind", "name", "each", "when", "items", "layer", "ramp", "shade", "radius", "points", "bend", "vertical", "wide", "level",
                      "boil", "bubbles", "rows", "keys", "round", "height", "reach", "power", "spread", "flicker", "halo"}) ||
        !Choice<K>(v, at, "kind", {{"pipe", K::kPipe}, {"collar", K::kCollar}, {"orb", K::kOrb}, {"sprite", K::kSprite},
                                   {"channel", K::kChannel}, {"hanger", K::kHanger}, {"light", K::kLight}}, p.kind, true) ||
        !Choice<E>(v, at, "each", {{"once", E::kOnce}, {"row", E::kRow}, {"joint", E::kJoint}}, p.each) ||
        !Choice<W>(v, at, "when", {{"always", W::kAlways}, {"row", W::kRow}, {"column", W::kColumn}}, p.when) ||
        !Choice<bool>(v, at, "layer", {{"back", false}, {"front", true}}, p.front) ||
        !Num(v, at, "shade", 0, 7, p.shade) || !Num(v, at, "radius", 0.5f, 32, p.radius) || !Num(v, at, "bend", 0, 24, p.bend) ||
        !Flag(v, at, "vertical", p.vertical) || !Int(v, at, "wide", 1, 9, p.wide) || !Num(v, at, "level", 0, 1, p.level) ||
        !Num(v, at, "boil", 0, 4, p.boil) || !Int(v, at, "bubbles", 0, 8, p.bubbles) || !Flag(v, at, "round", p.round) ||
        !Num(v, at, "height", 1, 64, p.height) || !Num(v, at, "reach", 1, 96, p.reach) || !Num(v, at, "power", 0, 12, p.power) ||
        !Num(v, at, "spread", 0, 64, p.spread) || !Num(v, at, "flicker", 0, 1, p.flicker) || !Num(v, at, "halo", 0, 96, p.halo)) {
      return false;
    }
    const bool plain = p.kind == K::kPipe || p.kind == K::kCollar || p.kind == K::kHanger;
    if (plain && !Ramp(v, at, "ramp", p.ramp)) return false;
    if (const Value* n = v.Find("items")) {
      float lo = 0, hi = 0;
      if (!n->Is(Kind::kArray) || n->array.size() != 2 || !Range(n->array[0], at + ".items", 0, 99, lo) ||
          !Range(n->array[1], at + ".items", 0, 99, hi)) {
        return Fail(at + ".items", "expected [min, max]");
      }
      p.min_items = static_cast<int>(lo), p.max_items = static_cast<int>(hi);
    }
    const Value* points = v.Find("points");
    const size_t need = p.kind == K::kHanger ? 0 : p.kind == K::kPipe || p.kind == K::kChannel ? 2 : 1;
    const size_t most = p.kind == K::kPipe ? kMaxPoints : need;
    const size_t have = points != nullptr && points->Is(Kind::kArray) ? points->array.size() : 0;
    if (have < need || have > most) return Fail(at + ".points", "wrong number of points");
    for (size_t i = 0; i < have; ++i) {
      PixelPoint q;
      if (!Point(points->array[i], at + ".points", q)) return false;
      if (q.index == kOwnJoint && p.each != E::kJoint) return Fail(at + ".points", "'joint' needs each: joint");
      p.points.push_back(q);
    }
    return p.kind != K::kSprite || Sprite(v, at, p);
  }

  bool Sprite(const Value& v, const std::string& at, PixelPart& p) {
    const Value* rows = v.Find("rows");
    const Value* keys = v.Find("keys");
    if (rows == nullptr || !rows->Is(Kind::kArray) || rows->array.empty() || rows->array.size() > kMaxRows) return Fail(at, "missing 'rows'");
    if (keys == nullptr || !keys->Is(Kind::kObject) || keys->object.size() > kMaxKeys) return Fail(at, "missing 'keys'");
    for (const auto& [name, k] : keys->object) {
      const std::string where = at + ".keys." + name;
      PixelKey o;
      if (name.size() != 1 || name == ".") return Fail(where, "expected a single character");
      o.symbol = name[0];
      if (!Keys(k, where, {"ramp", "shade", "x", "y", "opacity", "fire"}) || !Ramp(k, where, "ramp", o.ramp) ||
          !Num(k, where, "shade", 0, 7, o.shade) || !Num(k, where, "x", -1, 1, o.nx) || !Num(k, where, "y", -1, 1, o.ny) ||
          !Num(k, where, "opacity", 0, 1, o.opacity) || !Flag(k, where, "fire", o.fire)) {
        return false;
      }
      p.keys.push_back(o);
    }
    for (const Value& r : rows->array) {
      if (!r.Is(Kind::kString) || r.string.empty() || r.string.size() > kMaxColumns || r.string.size() != rows->array[0].string.size()) {
        return Fail(at + ".rows", "rows must have the same length");
      }
      for (const char c : r.string) {
        if (c != '.' && std::none_of(p.keys.begin(), p.keys.end(), [&](const PixelKey& k) { return k.symbol == c; })) {
          return Fail(at + ".rows", std::string("undefined key '") + c + "'");
        }
      }
      p.rows.push_back(r.string);
    }
    return true;
  }

  static constexpr int kOwnJoint = 1000;
  std::string& error_;
  std::map<std::string, int> ramps_;
};

}  // namespace

bool ReadPixelTheme(const Value& v, std::shared_ptr<const PixelTheme>& out, std::string& error) {
  auto t = std::make_shared<PixelTheme>();
  if (!Reader(error).Theme(v, *t)) return false;
  out = std::move(t);
  return true;
}

bool ReadSceneLayout(const Value& v, SceneLayout& out, std::string& error) { return Reader(error).Layout(v, out); }

}  // namespace suzu::render
