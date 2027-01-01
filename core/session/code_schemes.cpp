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

// 词典头里的造词规则
input::CodeEncoder read_encoder(config::Loader & loader, const std::string & dictionary) {
    input::CodeEncoder e;
    std::string ignored;
    const auto flat = loader.flat(dictionary + ".dict", &ignored);
    if (!flat) return e;
    const auto c = FlatConfig::parse(*flat);
    for (const auto & at : c.list_paths("encoder/rules")) {
        size_t least = static_cast<size_t>(std::max(0, c.get_int(at + "/length_equal").value_or(0))), most = least;
        if (const auto range = c.get_list(at + "/length_in_range"); range.size() == 2) {
            least = static_cast<size_t>(std::max(0, std::atoi(range[0].c_str())));
            most = static_cast<size_t>(std::max(0, std::atoi(range[1].c_str())));
        }
        if (auto r = input::CodeEncoder::parse(c.get_string(at + "/formula").value_or(""), least, most)) e.rules.push_back(std::move(*r));
    }
    for (const auto & p : c.get_list("encoder/exclude_patterns")) {
        try { e.exclude.emplace_back(p); } catch (const std::regex_error &) {}
    }
    return e;
}

std::string name_of(const FlatConfig & c, const std::string & id) { return c.get_string("schema/name").value_or(id); }

}  // namespace

std::vector<CodeSchemeInfo> list_code_schemes(const std::string & user_dir, const std::string & shared_dir) {
    std::map<std::string, std::string> found;
    for (const auto & dir : {tables_dir(user_dir), tables_dir(shared_dir)}) {
        std::error_code ec;
        if (dir.empty()) continue;
        for (const auto & e : fs::directory_iterator(fs::u8path(dir), ec)) {
            const std::string f = e.path().filename().u8string();
            if (f.size() > kSuffix.size() && f.compare(f.size() - kSuffix.size(), kSuffix.size(), kSuffix) == 0) found[f.substr(0, f.size() - kSuffix.size())];
        }
    }
    std::vector<CodeSchemeInfo> out;
    for (const auto & [id, unused] : found) {
        config::Loader loader = loader_of(user_dir, shared_dir);
        std::string err;
        const auto flat = loader.flat(id + ".schema", &err);
        if (!flat) continue;
        const auto c = FlatConfig::parse(*flat);
        out.push_back({id, name_of(c, id), read_rules(c).pinyin_key});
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
    const std::string dictionary = c.get_string("translator/dictionary").value_or(id);
    const auto files = dictionary_files(dictionary, tables_dir(user_dir), tables_dir(shared_dir), seen);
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
    std::shared_ptr<const TextTable> parts;      // 拆字，可有可无
    if (const std::string name = c.get_string("suzu/parts").value_or(""); plain_name(name)) {
        for (const std::string & dir : {tables_dir(user_dir), tables_dir(shared_dir)}) {
            const std::string path = dir.empty() ? dir : (fs::u8path(dir) / fs::u8path(name + ".txt")).u8string();
            if (path.empty()) continue;
            seen->push_back(config::stat_source(path));
            if (seen->back().size < 0) continue;
            parts = input::load_cached<TextTable>(input::cache_name(cache_dir, "code_parts", TextTable::format(), {path}), TextTable::open, [&]() -> std::shared_ptr<const TextTable> {
                TextTable::Builder b;
                each_row(path, false, [&](const auto & col) { if (col.size() > 1) b.add(col[0], col[1]); });
                return b.size() ? b.build() : nullptr;
            });
            break;
        }
    }
    s.table = std::make_shared<const input::CodeTable>(std::move(rules), std::move(words), std::move(codes), read_encoder(loader, dictionary), std::move(parts));
    return s;
}

std::vector<CodeKey> load_code_keys(const std::string & id, const std::string & user_dir, const std::string & shared_dir) {
    std::vector<CodeKey> out;
    if (!plain_name(id)) return out;
    config::Loader loader = loader_of(user_dir, shared_dir);
    std::string err;
    const auto flat = loader.flat(id + ".schema", &err);
    if (!flat) return out;
    const auto c = FlatConfig::parse(*flat);
    const std::string name = c.get_string("suzu/keys").value_or("");
    if (!plain_name(name) || dictionary_files(c.get_string("translator/dictionary").value_or(id), tables_dir(user_dir), tables_dir(shared_dir)).empty()) return out;
    const std::string keys = read_rules(c).keys;
    for (const std::string & dir : {tables_dir(user_dir), tables_dir(shared_dir)}) {
        const std::string path = dir.empty() ? dir : (fs::u8path(dir) / fs::u8path(name + ".txt")).u8string();
        std::error_code ec;
        if (path.empty() || !fs::is_regular_file(fs::u8path(path), ec)) continue;
        each_row(path, false, [&](const auto & col) {
            if (col.size() < 2 || col[0].size() != 1 || keys.find(col[0][0]) == std::string::npos) return;
            CodeKey k;
            k.key = col[0][0];
            if (std::any_of(out.begin(), out.end(), [&](const CodeKey & o) { return o.key == k.key; })) return;
            const auto has = [&](const std::string & r) {
                return std::find(k.main.begin(), k.main.end(), r) != k.main.end() || std::find(k.more.begin(), k.more.end(), r) != k.more.end();
            };
            for (size_t i = 1; i < std::min<size_t>(col.size(), 3); i++) {
                for (size_t p = 0; p < col[i].size();) {
                    const size_t e = std::min(col[i].find(' ', p), col[i].size());
                    if (std::string r(col[i].substr(p, e - p)); !r.empty() && !has(r)) (i == 1 ? k.main : k.more).push_back(std::move(r));
                    p = e + 1;
                }
            }
            if (!k.main.empty() || !k.more.empty()) out.push_back(std::move(k));
        });
        break;
    }
    return out;
}

}  // namespace suzu::session
