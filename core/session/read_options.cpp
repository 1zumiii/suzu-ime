// 从方案配置取会话选项
#include <algorithm>
#include <utility>

#include "session/pipeline_session.h"
#include "session/tool_name.h"

namespace suzu::session {

namespace {

input::PunctTable read_punct(const logic::ConfigReader & cfg, const std::string & path) {
    input::PunctTable t;
    for (const auto & key : cfg.get_keys(path)) {
        if (key.size() != 1) continue;
        const std::string at = path + "/" + key;
        input::Punct p;
        if (auto v = cfg.get_string(at)) p.text = {*v};
        else if (auto c = cfg.get_string(at + "/commit")) p.text = {*c};
        else if (auto pair = cfg.get_list(at + "/pair"); !pair.empty()) p = {input::Punct::Pair, pair};
        else p = {input::Punct::Choose, cfg.get_list(at)};
        if (!p.text.empty()) t[key[0]] = std::move(p);
    }
    return t;
}

}  // namespace

input::Options read_options(const logic::ConfigReader & cfg, std::shared_ptr<const Tables> tables) {
    input::Options o;
    o.search.sentences = 8;                  // 给重排的整句；显示几条由 sentence_keep 决定
    o.page_size = std::max(1, cfg.get_int("menu/page_size").value_or(5));
    for (char c : cfg.get_string("speller/initials").value_or("")) if (c >= 'A' && c <= 'Z') o.start_keys += c;
    o.punct.half = read_punct(cfg, "punctuator/half_shape");
    o.punct.full = read_punct(cfg, "punctuator/full_shape");
    // “/”在展平的路径里是分隔符，标点表里的这一项由导出方写成 slash
    for (auto * t : {&o.punct.half, &o.punct.full})
        if (auto v = cfg.get_string(std::string("punctuator/") + (t == &o.punct.half ? "half" : "full") + "_shape/slash"))
            (*t)['/'] = {input::Punct::Commit, {*v}};
    o.punct.digit_separators = cfg.get_string("punctuator/digit_separators").value_or("");
    for (const auto & tag : cfg.get_keys("recognizer/patterns"))
        if (auto p = cfg.get_string("recognizer/patterns/" + tag)) o.recognizer.add(tag, *p);
    for (const auto & f : cfg.get_list("engine/filters"))
        if (auto name = tool_name(f, "filter"); name && name->compare(0, 6, "search") == 0) {
            const std::string key = cfg.get_string("key_binder/search").value_or("`");
            o.aux_key = key.size() == 1 ? key[0] : 0;
        }
    if (tables) o.latin = [t = tables](const std::string & code, uint32_t from, bool lower) { return t->latin(code, from, lower); };
    if (tables) o.extras = [t = std::move(tables)](const std::string & code, const std::string & tag) { return t->extras(code, tag); };
    return o;
}

}  // namespace suzu::session
