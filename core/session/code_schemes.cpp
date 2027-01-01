#include "session/code_schemes.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>

#include "session/flat_config.h"
#include "session/rows.h"
#include "session/tables.h"

namespace suzu::session {

namespace fs = std::filesystem;
using input::CodeRules;
using input::TextTable;

namespace {

const std::string kSuffix = ".schema.yaml";

std::string tables_dir(const std::string & dir) { return dir.empty() ? dir : (fs::u8path(dir) / "tables").u8string(); }

// 方案里可以引用 default 等公用配置，所以原来的两个目录也找
config::Loader loader_of(const std::string & user_dir, const std::string & shared_dir) {
    return config::Loader({tables_dir(user_dir), tables_dir(shared_dir), user_dir, shared_dir});
}

bool plain_name(const std::string & id) {   // 标识来自设置，不能指到目录外面去
    return !id.empty() && id[0] != '.' && id.find_first_of("/\\:") == std::string::npos;
}

// 词典头里的 columns 与 sort
struct Header {
    std::vector<std::string> columns;
    bool original = false;                       // 按文件里的次序，不看词频
};
Header read_header(const std::string & path) {
    Header h;
    std::ifstream in(fs::u8path(path), std::ios::binary);
    bool columns = false;
    for (std::string l; std::getline(in, l) && l.compare(0, 3, "...") != 0;) {
        l.resize(std::min(l.find('#'), l.size()));
        while (!l.empty() && (l.back() == ' ' || l.back() == '\r' || l.back() == '\t')) l.pop_back();
        const size_t b = l.find_first_not_of(" \t");
        if (b == std::string::npos) continue;
        if (l.compare(b, 2, "- ") == 0) { if (columns) h.columns.push_back(l.substr(l.find_first_not_of(" \t", b + 1))); continue; }
        columns = l.compare(b, 8, "columns:") == 0;
        if (l.compare(b, 5, "sort:") == 0) h.original = l.find("original") != std::string::npos;
    }
    if (h.columns.empty()) h.columns = {"text", "code", "weight"};
    return h;
}

// 词频可以大过 32 位整数，只有先后有用，取对数存
int32_t rank_of(std::string_view s) {
    const double w = std::strtod(std::string(s).c_str(), nullptr);
    return w > 0 ? static_cast<int32_t>(std::log1p(std::min(w, 1e18)) * 1e7) : 0;
}

template <class F>
void each_entry(const std::vector<std::string> & files, F && f) {
    for (const auto & file : files) {
        const Header h = read_header(file);
        const auto column = [&](const char * name) { return static_cast<size_t>(std::find(h.columns.begin(), h.columns.end(), name) - h.columns.begin()); };
        const size_t text = column("text"), code = column("code"), weight = column("weight");
        each_row(file, true, [&](const auto & col) {
            if (text < col.size() && code < col.size()) f(col[text], col[code], !h.original && weight < col.size() ? rank_of(col[weight]) : 0);
        });
    }
}

CodeRules read_rules(const FlatConfig & c) {
    CodeRules r;
    const auto keys = [&](const char * path) {   // 大写字母留给英文与各种工具，空格用来选词
        std::string s = c.get_string(path).value_or("");
        s.erase(std::remove_if(s.begin(), s.end(), [](char x) { return x <= ' ' || x >= 0x7f || (x >= 'A' && x <= 'Z'); }), s.end());
        return s;
    };
    if (auto s = keys("speller/alphabet"); !s.empty()) r.keys = s;
    r.initials = keys("speller/initials");
    r.max_code = static_cast<size_t>(std::max(0, c.get_int("speller/max_code_length").value_or(0)));
    r.auto_select = c.get_bool("speller/auto_select").value_or(false);
    if (auto p = c.get_string("speller/auto_select_pattern"); p && !p->empty()) {
        try { r.auto_pattern = std::regex(*p, std::regex::ECMAScript | std::regex::optimize); }
        catch (const std::regex_error &) { r.auto_select = false; }   // 写错了就不自动上屏，不能变成处处上屏
    }
    const std::string clear = c.get_string("speller/auto_clear").value_or("");
    r.clear = clear == "auto" ? CodeRules::Clear::Auto : clear == "manual" ? CodeRules::Clear::Next : clear == "max_length" ? CodeRules::Clear::Full : CodeRules::Clear::Never;
    r.completion = c.get_bool("translator/enable_completion").value_or(true);
    // 反查的引导键：反查用的总是拼音，词典不用方案里写的那本，用当前的拼音词库
    for (const auto & t : c.get_list("engine/translators")) {
        const std::string script = "script_translator@";
        const std::string ns = t.compare(0, script.size(), script) == 0 ? t.substr(script.size()) : t == "reverse_lookup_translator" ? "reverse_lookup" : "";
        const std::string prefix = ns.empty() ? "" : c.get_string(ns + "/prefix").value_or("");
        if (prefix.size() == 1) { r.pinyin_key = prefix[0]; break; }
    }
    // 引导键不再当编码
    r.keys.erase(std::remove(r.keys.begin(), r.keys.end(), r.pinyin_key), r.keys.end());
    return r;
}

std::string name_of(const FlatConfig & c, const std::string & id) { return c.get_string("schema/name").value_or(id); }

}  // namespace

std::vector<std::pair<std::string, std::string>> list_code_schemes(const std::string & user_dir, const std::string & shared_dir) {
    std::map<std::string, std::string> found;
    for (const auto & dir : {tables_dir(user_dir), tables_dir(shared_dir)}) {
        std::error_code ec;
        if (dir.empty()) continue;
        for (const auto & e : fs::directory_iterator(fs::u8path(dir), ec)) {
            const std::string f = e.path().filename().u8string();
            if (f.size() > kSuffix.size() && f.compare(f.size() - kSuffix.size(), kSuffix.size(), kSuffix) == 0) found[f.substr(0, f.size() - kSuffix.size())];
        }
    }
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto & [id, unused] : found) {
        config::Loader loader = loader_of(user_dir, shared_dir);
        std::string err;
        if (const auto flat = loader.flat(id + ".schema", &err)) out.push_back({id, name_of(FlatConfig::parse(*flat), id)});
    }
    return out;
}

CodeScheme load_code_scheme(const std::string & id, const std::string & user_dir, const std::string & shared_dir, const std::string & cache_dir,
                            std::vector<config::Source> * seen, std::string * err) {
    CodeScheme s;
    s.id = id;
    if (!plain_name(id)) { *err = "码表方案的名字不对：" + id; return s; }
    config::Loader loader = loader_of(user_dir, shared_dir);
    const auto flat = loader.flat(id + ".schema", err);
    seen->insert(seen->end(), loader.sources().begin(), loader.sources().end());
    if (!flat) return s;
    const auto c = FlatConfig::parse(*flat);
    s.name = name_of(c, id);
    const auto files = dictionary_files(c.get_string("translator/dictionary").value_or(id), tables_dir(user_dir), tables_dir(shared_dir), seen);
    if (files.empty()) { *err = "找不到码表：" + id; return s; }
    CodeRules rules = read_rules(c);
    const auto cached = [&](const char * what, auto && fill) {
        return input::load_cached<TextTable>(input::cache_name(cache_dir, what, TextTable::format(), files), TextTable::open, [&]() -> std::shared_ptr<const TextTable> {
            TextTable::Builder b;
            each_entry(files, [&](std::string_view text, std::string_view code, int32_t weight) { fill(b, text, code, weight); });
            return b.size() ? b.build() : nullptr;
        });
    };
    auto words = cached("codes", [](TextTable::Builder & b, std::string_view text, std::string_view code, int32_t w) { b.add(code, text, w); });
    if (!words) { *err = "码表是空的：" + id; return s; }
    auto codes = cached("code_hints", [](TextTable::Builder & b, std::string_view text, std::string_view code, int32_t) { b.add(text, code, -static_cast<int32_t>(code.size())); });
    s.table = std::make_shared<const input::CodeTable>(std::move(rules), std::move(words), std::move(codes));
    return s;
}

}  // namespace suzu::session
