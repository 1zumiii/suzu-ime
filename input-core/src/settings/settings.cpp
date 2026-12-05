#include "settings/settings.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <regex>
#include <sstream>
#include <vector>

#include "util/json_lite.h"

namespace fs = std::filesystem;

namespace suzu::input::settings {

namespace {

const char * const kSchema = "rime_ice";
const char * const kSettingsFile = "suzu_settings.yaml";
const char * const kHook = "__patch: suzu_settings:/patch?";

enum class Type { Bool, Int, Float };

struct Field {
    const char * group;
    const char * path;
    Type type;
    double min, max, step;
    double def;          // Bool 时 0 或 1
    const char * label;
    const char * help;
    bool safe = false;   // 开关类、改了不影响排序准确率：设置应用里放在不加锁的“输入功能”页
};

// 与 suzu_settings.py 的 FIELDS 一致（顺序、范围、文案）。默认值取 rime-suzu 的 rime_ice.custom.yaml
// 与 Lua 里的默认值，只在用户目录还没有编译产物时使用
const Field kFields[] = {
    {"AI 排序", "llm_rerank/unified/top_gate", Type::Float, 0, 10, 0.1, 1.5, "首位门控",
     "模型把首位换成别的词时，新首位的模型分要比原首位高出这么多才换。调大更保守，0 为关闭。"},
    {"AI 排序", "llm_rerank/unified/alpha", Type::Float, 0, 2, 0.01, 0.05, "名次先验系数",
     "词库原顺序在总分里的权重。取很小的值即可，调大后更接近不用模型时的顺序。"},
    {"AI 排序", "llm_rerank/max_candidates", Type::Int, 2, 20, 1, 10, "参与重排的候选数",
     "词库前几个候选交给模型打分。同音字多时正确的字常在第 6 到 8 位，候选太少会排不进来。"},
    {"AI 排序", "llm_rerank/stage2", Type::Bool, 0, 0, 0, 1, "四字两阶段",
     "四个字的输入拆成两个两字词分别排序再拼接。方案菜单里的“单段/两段”开关也要开着才生效。"},
    {"AI 排序", "llm_rerank/unified/stick", Type::Float, 0, 5, 0.1, 1.5, "前缀稳定性",
     "提高新候选改变已显示前缀所需的评分差值。数值越大，长句输入时的前缀越稳定。0 为关闭。"},
    {"AI 排序", "llm_rerank/long_sentence_keep", Type::Int, 0, 10, 1, 2, "长句候选上限",
     "限制 6 字及以上整句候选的显示数量，仅保留排序最靠前的候选。0 为不限。"},
    {"个人习惯", "llm_rerank/pair_gamma", Type::Float, 0, 5, 0.1, 1.5, "个人词对系数",
     "前一个词到当前词的使用习惯在总分里的权重，0 为关闭。"},
    {"个人习惯", "llm_rerank/freq_beta", Type::Float, 0, 5, 0.1, 1.5, "词频系数",
     "本次会话里用过的词在总分里的权重。"},
    {"最近用过的词", "recent_boost_filter/idx", Type::Int, 1, 9, 1, 2, "提升到第几位",
     "最近用过的词提升到候选的第几个位置，1 为最前面。"},
    {"最近用过的词", "recent_boost_filter/window_hours", Type::Int, 1, 720, 1, 72, "时间窗口（小时）",
     "多少小时内用过算“最近”。"},
    {"最近用过的词", "recent_boost_filter/max_boost", Type::Int, 0, 5, 1, 2, "最多提升几个词",
     "每次最多提升几个最近用过的词，0 为不提升。"},
    {"最近用过的词", "recent_boost_filter/min_pair", Type::Float, 0, 10, 0.1, 1.5, "词对提升阈值",
     "词对计数至少多大才提升。约需重复出现两次才达到 1.5，单次偶然搭配不提升。"},
    {"编辑", "suzu_fix/cursor_swap", Type::Bool, 0, 0, 0, 1, "光标换词",
     "用鼠标或方向键把光标移到已输入的文字上时，候选窗列出可替换的同音词。按数字键替换，按 Esc 收起。", true},
};

const Field * find_field(const std::string & path) {
    for (const Field & f : kFields)
        if (path == f.path) return &f;
    return nullptr;
}

const char * type_name(Type t) {
    switch (t) {
        case Type::Bool: return "bool";
        case Type::Int: return "int";
        case Type::Float: return "float";
    }
    return "float";
}

// ---------------------------------------------------------------- 文件

fs::path upath(const std::string & s) { return fs::u8path(s); }

bool read_file(const fs::path & p, std::string * out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::ostringstream o;
    o << in.rdbuf();
    *out = o.str();
    return true;
}

bool write_atomic(const fs::path & p, const std::string & text) {
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        out.flush();
        if (!out) {
            std::error_code ec;
            fs::remove(tmp, ec);
            return false;
        }
    }
    std::error_code ec;
    fs::rename(tmp, p, ec);   // POSIX 上原子替换；Windows 上 std::filesystem 用 MoveFileEx 覆盖
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

std::vector<std::string> split_lines(const std::string & text) {
    std::vector<std::string> lines;
    size_t s = 0;
    while (s < text.size()) {
        size_t e = text.find('\n', s);
        if (e == std::string::npos) e = text.size();
        std::string l = text.substr(s, e - s);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(std::move(l));
        s = e + 1;
    }
    return lines;
}

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

std::string strip(const std::string & s) {
    size_t a = 0, b = s.size();
    while (a < b && is_space(s[a])) a++;
    while (b > a && is_space(s[b - 1])) b--;
    return s.substr(a, b - a);
}

std::string rstrip(const std::string & s) {
    size_t b = s.size();
    while (b > 0 && is_space(s[b - 1])) b--;
    return s.substr(0, b);
}

size_t leading_spaces(const std::string & s) {
    size_t n = 0;
    while (n < s.size() && s[n] == ' ') n++;
    return n;
}

// ---------------------------------------------------------------- 最小 YAML 读取（与 suzu_settings.py 相同的规则）

std::string strip_comment(const std::string & s) {
    std::string out;
    char q = 0;
    for (size_t i = 0; i < s.size(); i++) {
        char ch = s[i];
        if (q) {
            out.push_back(ch);
            if (ch == q) q = 0;
        } else if (ch == '"' || ch == '\'') {
            q = ch;
            out.push_back(ch);
        } else if (ch == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) {
            break;
        } else {
            out.push_back(ch);
        }
    }
    return rstrip(out);
}

std::string unquote(const std::string & raw) {
    std::string s = strip(raw);
    if (s.size() >= 2 && s.front() == s.back() && (s.front() == '"' || s.front() == '\'')) return s.substr(1, s.size() - 2);
    return s;
}

// 块状 YAML 里的“键: 标量”展开成 {路径: 字符串}。列表、流式写法和多行字符串跳过
std::map<std::string, std::string> yaml_scalars(const std::string & text) {
    static const std::regex kLine(R"re(^("[^"]*"|'[^']*'|[^:]+?)\s*:(?:\s+(.*))?$)re");
    std::map<std::string, std::string> out;
    std::vector<std::pair<size_t, std::string>> stack;
    for (const std::string & raw : split_lines(text)) {
        std::string line = strip_comment(raw);
        std::string body = strip(line);
        if (body.empty()) continue;
        std::string lead = line.substr(line.find_first_not_of(" \t\r\n\f\v"));
        if (lead.rfind("- ", 0) == 0 || body == "-") continue;
        size_t indent = leading_spaces(line);
        std::smatch m;
        if (!std::regex_match(body, m, kLine)) continue;
        std::string key = unquote(m[1].str());
        std::string val = m[2].matched ? strip(m[2].str()) : std::string();
        while (!stack.empty() && stack.back().first >= indent) stack.pop_back();
        std::string path;
        for (auto & kv : stack) path += kv.second + "/";
        path += key;
        if (val.empty() || val == "|" || val == ">") {
            stack.emplace_back(indent, key);
        } else if (val[0] != '{' && val[0] != '[') {
            out[path] = unquote(val);
        }
    }
    return out;
}

// 字符串转成字段的值；格式不对返回空
std::optional<double> parse_value(const Field & f, const std::string & raw) {
    std::string s = strip(raw);
    if (f.type == Type::Bool) {
        std::string l;
        for (char c : s) l.push_back((char)std::tolower((unsigned char)c));
        if (l == "true" || l == "yes" || l == "on") return 1.0;
        if (l == "false" || l == "no" || l == "off") return 0.0;
        return std::nullopt;
    }
    if (s.empty()) return std::nullopt;
    char * end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(v)) return std::nullopt;
    if (f.type == Type::Int) v = std::trunc(v);
    return v;
}

std::string fmt_yaml(const Field & f, double v) {
    if (f.type == Type::Bool) return v != 0 ? "true" : "false";
    if (f.type == Type::Int) return std::to_string((long long)v);
    double r = std::round(v * 1e6) / 1e6;   // 与 Python 的 repr(round(v, 6)) 一致
    std::string s = json::number(r);
    if (s.find_first_of(".en") == std::string::npos) s += ".0";
    return s;
}

std::string fmt_json(const Field & f, double v) {
    if (f.type == Type::Bool) return v != 0 ? "true" : "false";
    if (f.type == Type::Int) return std::to_string((long long)v);
    return json::number(v);
}

std::string fmt_num(double v) {
    return v == std::trunc(v) ? std::to_string((long long)v) : json::number(v);
}

// 校验前端提交的值。合法时返回规范化的值，否则返回空并写 *why（文案与 Python 版相同）
std::optional<double> check_value(const Field & f, const json::Value & v, std::string * why) {
    const std::string label = f.label;
    if (f.type == Type::Bool) {
        if (v.kind == json::Value::Bool) return v.b ? 1.0 : 0.0;
        *why = label + " 须为开或关";
        return std::nullopt;
    }
    if (v.kind != json::Value::Number || !std::isfinite(v.num)) {
        *why = label + " 须为数字";
        return std::nullopt;
    }
    double x = v.num;
    if (f.type == Type::Int && x != std::trunc(x)) {
        *why = label + " 须为整数";
        return std::nullopt;
    }
    if (x < f.min || x > f.max) {
        *why = label + " 须在 " + fmt_num(f.min) + " 到 " + fmt_num(f.max) + " 之间";
        return std::nullopt;
    }
    return x;
}

// ---------------------------------------------------------------- 接入（custom.yaml 末尾的 __patch）

struct Dir {
    fs::path root;
    fs::path custom() const { return root / (std::string(kSchema) + ".custom.yaml"); }
    fs::path settings() const { return root / kSettingsFile; }
    fs::path built() const { return root / "build" / (std::string(kSchema) + ".schema.yaml"); }
};

bool hook_present(const std::string & text) {
    static const std::regex kHookLine(R"re(^\s+__patch:\s*suzu_settings:/patch\??\s*$)re");
    for (const std::string & l : split_lines(text))
        if (std::regex_match(l, kHookLine)) return true;
    return false;
}

// patch: 映射的子项缩进。要求 patch 是最后一个顶层键，且其中没有别的 __patch。不满足时返回空
std::optional<size_t> hook_insert_point(const std::string & text) {
    static const std::regex kPatchKey(R"re(^patch:\s*(#.*)?$)re");
    static const std::regex kOtherPatch(R"re(^\s+__patch\s*:.*)re");
    std::vector<std::string> lines = split_lines(text);
    long last_top = -1;
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string & l = lines[i];
        if (!l.empty() && !is_space(l[0]) && l[0] != '#') last_top = (long)i;
    }
    if (last_top < 0 || !std::regex_match(lines[(size_t)last_top], kPatchKey)) return std::nullopt;
    size_t child = 0;
    bool found = false;
    for (size_t i = (size_t)last_top + 1; i < lines.size(); i++) {
        std::string s = strip(lines[i]);
        if (!s.empty() && s[0] != '#') {
            child = leading_spaces(lines[i]);
            found = true;
            break;
        }
    }
    if (!found || child == 0) child = 2;
    for (size_t i = (size_t)last_top + 1; i < lines.size(); i++)
        if (std::regex_match(lines[i], kOtherPatch)) return std::nullopt;
    return child;
}

// 'ok'、'missing'（可自动接入）、'manual'（须手动接入）
std::string hook_state(const Dir & d) {
    std::string text;
    if (!read_file(d.custom(), &text)) return "missing";
    if (hook_present(text)) return "ok";
    return hook_insert_point(text) ? "missing" : "manual";
}

SuzuStatus ensure_hook(const Dir & d) {
    std::string text;
    if (!read_file(d.custom(), &text)) {
        return write_atomic(d.custom(), std::string("# 由 Suzu 设置页创建\npatch:\n  ") + kHook + "\n") ? SUZU_OK : SUZU_E_IO;
    }
    if (hook_present(text)) return SUZU_OK;
    auto indent = hook_insert_point(text);
    if (!indent) return SUZU_E_VALIDATION;
    fs::path backup = d.custom();
    backup += ".bak-before-settings";
    std::error_code ec;
    if (!fs::exists(backup, ec)) {
        std::ofstream b(backup, std::ios::binary);
        b << text;
        if (!b) return SUZU_E_IO;
    }
    std::string out = text;
    if (!out.empty() && out.back() != '\n') out += "\n";
    std::string pad(*indent, ' ');
    out += "\n" + pad + "# Suzu 设置页的覆盖值（" + kSettingsFile + "），文件不存在时不影响部署\n" + pad + kHook + "\n";
    return write_atomic(d.custom(), out) ? SUZU_OK : SUZU_E_IO;
}

// ---------------------------------------------------------------- 覆盖值与生效值

std::map<std::string, double> read_overrides(const Dir & d) {
    std::map<std::string, double> out;
    std::string text;
    if (!read_file(d.settings(), &text)) return out;
    for (auto & kv : yaml_scalars(text)) {
        if (kv.first.rfind("patch/", 0) != 0) continue;
        const Field * f = find_field(kv.first.substr(6));
        if (!f) continue;
        if (auto v = parse_value(*f, kv.second)) out[f->path] = *v;
    }
    return out;
}

std::map<std::string, double> read_effective(const Dir & d) {
    std::map<std::string, double> out;
    std::string text;
    if (!read_file(d.built(), &text)) return out;
    auto flat = yaml_scalars(text);
    for (const Field & f : kFields) {
        auto it = flat.find(f.path);
        if (it == flat.end()) continue;
        if (auto v = parse_value(f, it->second)) out[f.path] = *v;
    }
    return out;
}

bool write_overrides(const Dir & d, const std::map<std::string, double> & values) {
    std::string text = std::string("# 由 Suzu 设置页生成，请在设置页里修改。经 ") + kSchema +
                       ".custom.yaml 末尾的 __patch 引用，优先于其中的同名设置。\npatch:\n";
    for (const Field & f : kFields) {
        auto it = values.find(f.path);
        if (it != values.end()) text += std::string("  \"") + f.path + "\": " + fmt_yaml(f, it->second) + "\n";
    }
    return write_atomic(d.settings(), text);
}

std::mutex & write_mutex() {
    static std::mutex mu;
    return mu;
}

}  // namespace

std::string describe_json() {
    std::string o = "[";
    bool first = true;
    for (const Field & f : kFields) {
        if (!first) o += ",";
        first = false;
        o += "{\"key\":" + json::quote(f.path) + ",\"group\":" + json::quote(f.group) +
             ",\"type\":" + json::quote(type_name(f.type)) + ",\"label\":" + json::quote(f.label) +
             ",\"help\":" + json::quote(f.help) + ",\"default\":" + fmt_json(f, f.def);
        if (f.safe) o += ",\"safe\":true";
        if (f.type != Type::Bool)
            o += ",\"min\":" + json::number(f.min) + ",\"max\":" + json::number(f.max) + ",\"step\":" + json::number(f.step);
        o += "}";
    }
    o += "]";
    return o;
}

SuzuStatus read_json(const std::string & user_data_dir, std::string * out_json) {
    Dir d{upath(user_data_dir)};
    std::error_code ec;
    if (!fs::is_directory(d.root, ec)) return SUZU_E_NOT_FOUND;
    auto over = read_overrides(d);
    auto eff = read_effective(d);
    std::string o = "{";
    bool first = true;
    for (const Field & f : kFields) {
        double v = f.def;
        if (auto it = over.find(f.path); it != over.end()) v = it->second;
        else if (auto it2 = eff.find(f.path); it2 != eff.end()) v = it2->second;
        if (!first) o += ",";
        first = false;
        o += json::quote(f.path) + ":" + fmt_json(f, v);
    }
    o += "}";
    *out_json = std::move(o);
    return SUZU_OK;
}

SuzuStatus write_json(const std::string & user_data_dir, const std::string & changes_json, std::string * out_errors) {
    out_errors->clear();
    Dir d{upath(user_data_dir)};
    std::error_code ec;
    if (!fs::is_directory(d.root, ec)) return SUZU_E_NOT_FOUND;

    std::vector<std::pair<std::string, json::Value>> changes;
    std::string perr;
    if (!json::parse_flat_object(changes_json, &changes, &perr)) return SUZU_E_INVALID_ARGUMENT;

    std::map<std::string, std::string> errors;
    std::map<std::string, std::optional<double>> clean;   // 空 = 删除覆盖
    for (auto & kv : changes) {
        const Field * f = find_field(kv.first);
        if (!f) {
            errors[kv.first] = "未知设置：" + kv.first;
            continue;
        }
        if (kv.second.kind == json::Value::Null) {
            clean[f->path] = std::nullopt;
            continue;
        }
        std::string why;
        if (auto v = check_value(*f, kv.second, &why)) clean[f->path] = *v;
        else errors[f->path] = why;
    }

    std::lock_guard<std::mutex> lk(write_mutex());
    if (errors.empty() && hook_state(d) == "manual")
        errors["__patch"] = std::string(kSchema) + ".custom.yaml 的结构无法自动接入，请在 patch: 下手动加一行：" + kHook;
    if (!errors.empty()) {
        std::string o = "{";
        bool first = true;
        for (auto & kv : errors) {
            if (!first) o += ",";
            first = false;
            o += json::quote(kv.first) + ":" + json::quote(kv.second);
        }
        *out_errors = o + "}";
        return SUZU_E_VALIDATION;
    }

    auto values = read_overrides(d);
    for (auto & kv : clean) {
        if (kv.second) values[kv.first] = *kv.second;
        else values.erase(kv.first);
    }
    // 先写覆盖文件再接入：接入失败时覆盖文件没有被引用，部署照常
    if (!write_overrides(d, values)) return SUZU_E_IO;
    SuzuStatus hs = ensure_hook(d);
    return hs == SUZU_E_VALIDATION ? SUZU_E_INTERNAL : hs;
}

}  // namespace suzu::input::settings
