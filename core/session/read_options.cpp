// 从方案配置取会话选项
#include <algorithm>
#include <utility>

#include "addons/addon_util.h"
#include "logic/input_tools.h"
#include "session/pipeline_session.h"
#include "session/tool_name.h"

namespace suzu::session {

namespace {

input::PunctTable read_punct(const logic::ConfigReader & cfg, const std::string & path) {
    input::PunctTable t;
    for (const auto & key : cfg.get_keys(path)) {
        const char c = key == "slash" ? '/' : key[0];   // “/”在展平的路径里是分隔符，合并配置时写成 slash
        if (key.size() != 1 && c != '/') continue;
        const std::string at = path + "/" + key;
        input::Punct p;
        if (auto v = cfg.get_string(at)) p.text = {*v};
        else if (auto c = cfg.get_string(at + "/commit")) p.text = {*c};
        else if (auto pair = cfg.get_list(at + "/pair"); !pair.empty()) p = {input::Punct::Pair, pair};
        else p = {input::Punct::Choose, cfg.get_list(at)};
        if (!p.text.empty()) t[c] = std::move(p);
    }
    return t;
}

// ascii_composer/switch_key：单独按一下 Shift、开大写时怎样切换中英。方案里没写就用 default.yaml 的
void read_switch_keys(const logic::ConfigReader & cfg, const logic::ConfigReader * base, input::Options & o) {
    using S = input::SwitchStyle;
    const std::string at = "ascii_composer/switch_key";
    const logic::ConfigReader * from = !cfg.get_keys(at).empty() ? &cfg : base && !base->get_keys(at).empty() ? base : nullptr;
    if (!from) return;
    static const std::pair<const char *, S> styles[] = {
        {"noop", S::None}, {"commit_code", S::CommitCode}, {"commit_text", S::CommitText}, {"clear", S::Clear},
        {"inline_ascii", S::Inline}, {"set_ascii_mode", S::ToAscii}, {"unset_ascii_mode", S::ToChinese}};
    for (const auto & key : from->get_keys(at)) {
        const std::string name = from->get_string(at + "/" + key).value_or("");
        const auto it = std::find_if(std::begin(styles), std::end(styles), [&](const auto & s) { return name == s.first; });
        const bool known = it != std::end(styles);
        if (known && key == "Shift_L") o.shift_left = it->second;
        else if (known && key == "Shift_R") o.shift_right = it->second;
        else if (known && key == "Caps_Lock" && it->second <= S::Clear) o.caps = it->second;
        else if (name != "noop") o.ignored_keys++;
    }
}

// key_binder/bindings：组合中把一个键当作另一个键。切换开关的几条由 key_binder/toggle_* 管，不在这里读
void read_bindings(const logic::ConfigReader & cfg, input::Options & o) {
    using B = input::KeyBinding;
    const auto at = [](int i) { return "key_binder/bindings/@" + std::to_string(i); };
    if (cfg.get_keys(at(0)).empty()) return;
    o.bindings.clear();
    for (int i = 0; !cfg.get_keys(at(i)).empty(); i++) {
        const std::string accept = cfg.get_string(at(i) + "/accept").value_or(""), when = cfg.get_string(at(i) + "/when").value_or("");
        const auto send = cfg.get_string(at(i) + "/send");
        if (!send) {                             // toggle、select 等；默认配置自带的几条另有内置的快捷键
            static const char * const builtin[] = {"Control+Shift+3", "Control+Shift+numbersign", "Control+Shift+4",
                                                   "Control+Shift+dollar", "Control+Shift+5", "Control+Shift+percent"};
            if (std::find(std::begin(builtin), std::end(builtin), accept) == std::end(builtin)) o.ignored_keys++;
            continue;
        }
        const auto from = addons::parse_key_spec(accept), to = addons::parse_key_spec(*send);
        const bool known = when == "paging" || when == "has_menu" || when == "composing" || when == "always";
        if (!known || !from.valid || !to.valid || (from.mask | to.mask) & input::kRelease) { o.ignored_keys++; continue; }
        const B b{from.keycode, from.mask, to.keycode, to.mask, when == "paging" ? B::Paging : when == "has_menu" ? B::HasMenu : B::Composing};
        // 条件窄的在前；同一条件下后写的在前，盖过先写的
        o.bindings.insert(std::lower_bound(o.bindings.begin(), o.bindings.end(), b, [](const B & x, const B & y) { return x.when < y.when; }), b);
    }
}

}  // namespace

// 关掉的工具连识别规则一起去掉：否则 U62fc 仍被当作一整段编码，既没有候选，数字也不能选词
ToolRules read_tool_rules(const logic::ConfigReader & cfg) {
    ToolRules r;
    for (const auto & tag : cfg.get_keys("recognizer/patterns")) {
        const char * tool = logic::tools::of_rule(tag);
        if (tool && !logic::tools::on(cfg, tool)) continue;
        if (auto p = cfg.get_string("recognizer/patterns/" + tag)) r.recognizer.add(tag, *p);
    }
    if (!logic::tools::on(cfg, logic::tools::kPartsFilter)) return r;
    for (const auto & f : cfg.get_list("engine/filters"))
        if (auto name = tool_name(f, "filter"); name && name->compare(0, 6, "search") == 0) {
            const std::string key = cfg.get_string("key_binder/search").value_or("`");
            r.aux_key = key.size() == 1 ? key[0] : 0;
        }
    return r;
}

input::Options read_options(const logic::ConfigReader & cfg, std::shared_ptr<const Tables> tables, const logic::ConfigReader * base) {
    input::Options o;
    o.search.sentences = 8;                  // 给重排的整句；显示几条由 sentence_keep 决定
    o.page_size = std::max(1, cfg.get_int("menu/page_size").value_or(5));
    o.select_keys = cfg.get_string("menu/alternative_select_keys").value_or("");
    o.select_labels = cfg.get_list("menu/alternative_select_labels");
    read_switch_keys(cfg, base, o);
    read_bindings(cfg, o);
    for (char c : cfg.get_string("speller/initials").value_or("")) if (c >= 'A' && c <= 'Z') o.start_keys += c;
    o.punct.half = read_punct(cfg, "punctuator/half_shape");
    o.punct.full = read_punct(cfg, "punctuator/full_shape");
    o.punct.digit_separators = cfg.get_string("punctuator/digit_separators").value_or("");
    ToolRules rules = read_tool_rules(cfg);
    o.recognizer = std::move(rules.recognizer);
    o.aux_key = rules.aux_key;
    if (tables) o.latin = [t = tables](const std::string & code, uint32_t from, bool lower) { return t->latin(code, from, lower); };
    if (tables) o.fixed_latin = [t = tables](const std::string & code, uint32_t from) { return t->fixed_latin(code, from); };
    if (tables) o.extras = [t = std::move(tables)](const std::string & code, const std::string & tag) { return t->extras(code, tag); };
    return o;
}

}  // namespace suzu::session
