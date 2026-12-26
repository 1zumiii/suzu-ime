#include "nodes.h"

#include <string>
#include <string_view>
#include <vector>

namespace suzu::appearance {

namespace {

// basic 始终显示，type 按节点类型显示，extra 由用户添加
enum class Tier { kBasic, kType, kExtra };

struct Param {
  const char* id;
  double step = 1;
  const char* unit = "";
};

struct Module {
  const char* id;
  Tier tier;
  std::vector<Param> params;
};

// 文字的属性，五种文字同一份
const std::vector<Module>& TextModules() {
  static const auto* all = new std::vector<Module>{
      {"color", Tier::kBasic, {{"color"}}},
      {"type", Tier::kType, {{"font"}, {"size", 0.5, "pt"}, {"weight", 50}, {"scale", 0.05, "%"}, {"stroke", 0.05, "%"}, {"spacing", 0.5, "pt"}}},
      {"glow", Tier::kExtra, {{"glow_color"}, {"glow_size", 0.5, "pt"}, {"glow_strength", 0.05, "%"}}},
      {"offset", Tier::kExtra, {{"offset_x", 0.5, "pt"}, {"offset_y", 0.5, "pt"}}},
  };
  return *all;
}

// 某个状态下的一个属性存在哪个键；没设时跟随 follow 那个键
struct Slot {
  const char* param;
  std::string key;
  std::string follow;
};

struct TextNode {
  const char* id;
  const char* parent;
  const char* other;   // 平时以外的那个状态
  std::vector<Slot> normal, active;   // active 里没有的属性两种状态共用
};

std::vector<Slot> Glow(const std::string& name, const std::string& follow) {
  std::vector<Slot> out;
  for (const char* p : {"glow_color", "glow_size", "glow_strength"}) out.push_back({p, name + "_" + p, follow.empty() ? "" : follow + "_" + p});
  return out;
}

std::vector<Slot> Join(std::vector<Slot> a, std::vector<Slot> b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

const std::vector<TextNode>& TextNodes() {
  static const auto* all = new std::vector<TextNode>{
      {"text", "item", "selected",
       Join({{"color", "color_text", ""}, {"font", "font_family", ""}, {"size", "font_size", ""}, {"weight", "font_weight", ""},
             {"offset_x", "text_offset_x", ""}, {"offset_y", "text_offset_y", ""}}, Glow("text", "")),
       Join({{"color", "color_highlight_text", ""}, {"size", "highlight_font_size", "font_size"}, {"weight", "highlight_font_weight", "font_weight"}},
            Glow("highlight_text", "text"))},
      {"label", "item", "selected",
       Join({{"color", "color_label", ""}, {"font", "label_font_family", "font_family"}, {"size", "label_font_size", ""}, {"weight", "label_font_weight", "font_weight"},
             {"spacing", "label_spacing", ""}, {"offset_x", "label_offset_x", ""}, {"offset_y", "label_offset_y", ""}}, Glow("label", "text")),
       Join({{"color", "color_highlight_label", "color_highlight_text"}}, Glow("highlight_label", "highlight_text"))},
      {"comment", "item", "selected",
       Join({{"color", "color_comment", ""}, {"font", "comment_font_family", "font_family"}, {"size", "comment_font_size", "label_font_size"},
             {"weight", "comment_font_weight", "label_font_weight"}, {"spacing", "comment_spacing", ""},
             {"offset_x", "comment_offset_x", ""}, {"offset_y", "comment_offset_y", ""}}, Glow("comment", "text")),
       Join({{"color", "color_highlight_comment", "color_highlight_text"}}, Glow("highlight_comment", "highlight_text"))},
      {"marker", "item", "selected",
       Join({{"color", "color_marker", "color_comment"}, {"scale", "badge_scale", ""}, {"stroke", "badge_stroke", ""}, {"spacing", "badge_offset_x", ""},
             {"offset_x", "badge_shift_x", ""}, {"offset_y", "badge_offset_y", ""}}, Glow("marker", "text")),
       Join({{"color", "color_highlight_marker", "color_highlight_text"}}, Glow("highlight_marker", "highlight_text"))},
      {"arrow", "pager", "disabled",
       Join({{"color", "color_pager", ""}, {"font", "pager_font_family", ""}, {"size", "pager_font_size", ""}, {"weight", "pager_font_weight", ""},
             {"spacing", "pager_spacing", ""}, {"offset_x", "pager_offset_x", ""}, {"offset_y", "pager_offset_y", ""}}, Glow("pager", "")),
       Join({{"color", "color_disabled_pager", "color_pager"}}, Glow("disabled_pager", ""))},
  };
  return *all;
}

Value Slots(const std::vector<Slot>& slots) {
  Value out = Object();
  for (const Slot& s : slots) {
    Value v = KeyInfo(s.key);
    if (!s.follow.empty()) Set(v, "follow", String(s.follow));
    Set(out, s.param, std::move(v));
  }
  return out;
}

}  // namespace

Value Nodes() {
  static constexpr const char* kTiers[] = {"basic", "type", "extra"};
  Value nodes = Array(), modules = Array();
  for (const Module& m : TextModules()) {
    Value params = Array();
    for (const Param& p : m.params) params.array.push_back(Object({{"id", String(p.id)}, {"step", Number(p.step)}, {"unit", String(p.unit)}}));
    modules.array.push_back(Object({{"id", String(m.id)}, {"type", String("text")}, {"tier", String(kTiers[static_cast<size_t>(m.tier)])}, {"params", std::move(params)}}));
  }
  for (const TextNode& n : TextNodes()) {
    nodes.array.push_back(Object({{"id", String(n.id)}, {"type", String("text")}, {"parent", String(n.parent)}, {"states", Strings({"normal", n.other})},
                                  {"normal", Slots(n.normal)}, {n.other, Slots(n.active)}}));
  }
  // 容器在场景文件里，属性用场景的操作改。effects 是能加的效果，见 effect 操作
  struct Box { const char *id, *parent, *state, *slot; bool lifts; };
  for (const Box& b : {Box{"panel", "", "normal", "panel", false}, Box{"frame", "panel", "normal", "base", false}, Box{"plate", "item", "normal", "item", false},
                       Box{"plate", "item", "selected", "selected", true}, Box{"plate", "pager", "normal", "pager", false}}) {
    Value effects = Strings({"glow", "gradient", "texture", "reflect", "outline", "shadow"});
    if (std::string_view(b.slot) != "base") effects.array.push_back(String("glass"));
    if (b.lifts) effects.array.push_back(String("lift"));
    nodes.array.push_back(Object({{"id", String(b.id)}, {"type", String("box")}, {"parent", String(b.parent)}, {"states", Strings({b.state})},
                                  {"slot", String(b.slot)}, {"effects", std::move(effects)}}));
  }
  return Object({{"nodes", std::move(nodes)}, {"modules", std::move(modules)}});
}

}  // namespace suzu::appearance
