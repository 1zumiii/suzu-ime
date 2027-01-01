#include "settings/settings.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <regex>
#include <sstream>
#include <string_view>
#include <vector>

#include "logic/shuangpin_schemes.h"
#include "logic/t9.h"
#include "settings/settings_fields.h"
#include "util/json_lite.h"

namespace fs = std::filesystem;

namespace suzu::input::settings {

namespace {

const char * const kHook = "__patch: suzu_settings:/patch?";

// 跟设备走的字段：设置备份与设备同步不带
// 码表方案：另一台设备上不一定有
bool code_field(const Field & f) { return std::string_view(f.path).substr(0, 11) == "suzu_table/"; }
bool device_only(const Field & f) { return code_field(f) || std::string_view(f.path) == kHwAccelPath || std::string_view(f.path) == kT9Enabled; }

// 随时可按的快捷键：必须带 Ctrl、Alt 或 Win，或者是 F1～F12，否则会吞掉正常打字的键
bool is_global_key(const Field & f) {
    return std::string_view(f.path).rfind("key_binder/toggle_", 0) == 0;
}

bool is_switch_key(const Field & f) { return std::string_view(f.path) == logic::kSwitchKeyPath; }
// 可以留空（不用按键）的快捷键
bool clearable(const Field & f) { return std::string_view(f.path) == "key_binder/toggle_full_shape"; }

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
        case Type::Key: return "key";
        case Type::Choice:
        case Type::Name: return "choice";
    }
    return "float";
}

SettingVal default_val(const Field & f, const Profile & p) {
    if (f.type == Type::Key || f.type == Type::Name) return SettingVal::from_str(f.def_str ? f.def_str : "");
    if (f.path == kMixedMode) return SettingVal::from_num(p.mixed_mode_default);
    return SettingVal::from_num(f.def);
}

bool valid_key_spec(const std::string & s) {
    if (s.empty() || s.size() > 64) return false;
    for (unsigned char c : s) {
        if (c <= 0x20 || c >= 0x7f || c == '"' || c == '\'' || c == '\\') return false;
    }
    // 允许单个键名或 Modifier+Key 格式，修饰键仅限 Control / Shift / Alt / Super
    size_t start = 0;
    while (start < s.size()) {
        size_t plus = s.find('+', start);
        if (plus == std::string::npos) {
            return start < s.size();
        }
        std::string mod = s.substr(start, plus - start);
        if (mod != "Control" && mod != "Shift" && mod != "Alt" && mod != "Super") return false;
        start = plus + 1;
        if (start >= s.size()) return false;
    }
    return false;
}

// 快捷键的规范写法，用来判断两个设置是不是同一个键：修饰键排序；按住 Shift 时
// 美式键位同一个键的两种写法（3 与 numbersign、grave 与 asciitilde、d 与 D）算同一个（与 addons::KeySpec 一致）
std::string canonical_key(const std::string & spec) {
    static const std::pair<const char *, char> kNames[] = {
        {"space", ' '}, {"exclam", '!'}, {"quotedbl", '"'}, {"numbersign", '#'}, {"dollar", '$'},
        {"percent", '%'}, {"ampersand", '&'}, {"apostrophe", '\''}, {"parenleft", '('}, {"parenright", ')'},
        {"asterisk", '*'}, {"plus", '+'}, {"comma", ','}, {"minus", '-'}, {"period", '.'}, {"slash", '/'},
        {"colon", ':'}, {"semicolon", ';'}, {"less", '<'}, {"equal", '='}, {"greater", '>'}, {"question", '?'},
        {"at", '@'}, {"bracketleft", '['}, {"backslash", '\\'}, {"bracketright", ']'}, {"asciicircum", '^'},
        {"underscore", '_'}, {"grave", '`'}, {"braceleft", '{'}, {"bar", '|'}, {"braceright", '}'},
        {"asciitilde", '~'}};
    static constexpr char kShifted[] = "!@#$%^&*()_+{}|:\"<>?~";
    static constexpr char kPlain[] = "1234567890-=[]\\;',./`";
    std::string s = spec;
    if (s.size() >= 2 && s.front() == '{' && s.back() == '}') s = s.substr(1, s.size() - 2);
    bool ctrl = false, alt = false, shift = false, super = false;
    size_t start = 0, plus;
    while ((plus = s.find('+', start)) != std::string::npos && plus + 1 < s.size()) {
        const std::string mod = s.substr(start, plus - start);
        if (mod == "Control") ctrl = true;
        else if (mod == "Alt") alt = true;
        else if (mod == "Shift") shift = true;
        else if (mod == "Super") super = true;
        start = plus + 1;
    }
    std::string key = s.substr(start);
    for (const auto & n : kNames)
        if (key == n.first) key = std::string(1, n.second);
    if (shift && key.size() == 1) {
        char c = key[0];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        for (int i = 0; kShifted[i] != 0; i++)
            if (kShifted[i] == c) c = kPlain[i];
        key[0] = c;
    }
    return std::string(ctrl ? "C" : "") + (alt ? "A" : "") + (shift ? "S" : "") + (super ? "W" : "") + "|" + key;
}

bool has_chord_modifier(const std::string & spec) {
    const std::string c = canonical_key(spec);
    const std::string mods = c.substr(0, c.find('|'));
    if (mods.find_first_of("CAW") != std::string::npos) return true;
    const std::string key = c.substr(c.find('|') + 1);
    return key.size() >= 2 && key.size() <= 3 && key[0] == 'F' && std::isdigit(static_cast<unsigned char>(key[1]));
}

// 设置页改不了的按键：打字、选词、翻页、编辑键（rime_ice.schema.yaml 的 editor 与 default.yaml 的 key_binder）
// 以及系统切换输入法的 Ctrl+空格。快捷键设成这些键会让原来的功能失效，返回被占用的功能名
const char * fixed_key_use(const Field & f, const std::string & spec) {
    const std::string c = canonical_key(spec);
    const std::string mods = c.substr(0, c.find('|'));
    const std::string key = c.substr(c.find('|') + 1);
    if ((mods.empty() || mods == "S") && key.size() == 1) {
        const char ch = key[0];
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) return "输入拼音";
        if (ch >= '0' && ch <= '9') return mods.empty() ? "选词" : "输入标点";
    }
    static const std::pair<const char *, const char *> kFixed[] = {
        {"space", "上屏高亮的候选"}, {"Return", "上屏原始输入"}, {"Control+Return", "上屏转换后的输入"},
        {"Control+Shift+Return", "上屏注释"}, {"BackSpace", "退格"}, {"Control+BackSpace", "删除一个音节"},
        {"Delete", "向后删除"}, {"Escape", "取消输入"}, {"Tab", "移到下一个音节"}, {"Shift+Tab", "移到上一个音节"},
        {"Alt+Left", "移到上一个音节"}, {"Alt+Right", "移到下一个音节"}, {"Left", "移动光标"}, {"Right", "移动光标"},
        {"Up", "移动高亮"}, {"Down", "移动高亮"}, {"Page_Up", "翻页"}, {"Page_Down", "翻页"}, {"Home", "移动光标"},
        {"End", "移动光标"}, {"minus", "翻页"}, {"equal", "翻页"}, {"apostrophe", "分隔音节"}, {"grave", "部件辅码"},
        {"Control+space", "系统切换输入法"},
    };
    for (const auto & k : kFixed)
        if (canonical_key(k.first) == c) return k.second;
    return nullptr;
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

// 文件名里能用的字符，不含路径分隔符；空为不用
bool valid_name(const std::string & s) {
    return s.size() <= 64 && (s.empty() || s[0] != '.') &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= 0x80 || std::isalnum(c) || c == '_' || c == '-' || c == '.'; });
}

// 字符串转成字段的值；格式不对返回空
std::optional<SettingVal> parse_value(const Field & f, const std::string & raw) {
    std::string s = strip(raw);
    if (f.type == Type::Name) return valid_name(s) ? std::optional<SettingVal>(SettingVal::from_str(s)) : std::nullopt;
    if (f.type == Type::Key) {
        if (s.empty() && clearable(f)) return SettingVal::from_str(s);
        if (!valid_key_spec(s) || (logic::is_modifier_name(s) && !(is_switch_key(f) && logic::lone_switch_key(s)))) return std::nullopt;
        return SettingVal::from_str(s);
    }
    if (f.type == Type::Bool) {
        std::string l;
        for (char c : s) l.push_back((char)std::tolower((unsigned char)c));
        if (l == "true" || l == "yes" || l == "on") return SettingVal::from_num(1.0);
        if (l == "false" || l == "no" || l == "off") return SettingVal::from_num(0.0);
        return std::nullopt;
    }
    if (s.empty()) return std::nullopt;
    char * end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(v)) return std::nullopt;
    if (f.type == Type::Int || f.type == Type::Choice) v = std::trunc(v);
    // 取值范围收窄后（如“提升到第几位”去掉了 1），旧文件里的值收进范围，设置页不显示越界的数
    if (f.type != Type::Bool) v = std::clamp(v, f.min, f.max);
    return SettingVal::from_num(v);
}

std::string fmt_yaml(const Field & f, const SettingVal & v) {
    if (f.type == Type::Key || f.type == Type::Name) return json::quote(v.str);
    if (f.type == Type::Bool) return v.num != 0 ? "true" : "false";
    if (f.type == Type::Int || f.type == Type::Choice) return std::to_string((long long)v.num);
    double r = std::round(v.num * 1e6) / 1e6;   // 与 Python 的 repr(round(v, 6)) 一致
    std::string s = json::number(r);
    if (s.find_first_of(".en") == std::string::npos) s += ".0";
    return s;
}

std::string fmt_json(const Field & f, const SettingVal & v) {
    if (f.type == Type::Key || f.type == Type::Name) return json::quote(v.str);
    if (f.type == Type::Bool) return v.num != 0 ? "true" : "false";
    if (f.type == Type::Int || f.type == Type::Choice) return std::to_string((long long)v.num);
    return json::number(v.num);
}

std::string fmt_num(double v) {
    return v == std::trunc(v) ? std::to_string((long long)v) : json::number(v);
}

// 校验前端提交的值。合法时返回规范化的值，否则返回空并写 *why（文案与 Python 版相同）
std::optional<SettingVal> check_value(const Field & f, const json::Value & v, std::string * why) {
    const std::string label = f.label;
    if (f.type == Type::Name) {
        if (v.kind == json::Value::String && valid_name(v.str)) return SettingVal::from_str(v.str);
        *why = label + " 的名字不对";
        return std::nullopt;
    }
    if (f.type == Type::Key) {
        if (v.kind != json::Value::String) {
            *why = label + " 须为快捷键字符串";
            return std::nullopt;
        }
        std::string s = strip(v.str);
        if ((s.empty() && clearable(f)) || (is_switch_key(f) && logic::lone_switch_key(s))) return SettingVal::from_str(s);
        if (logic::is_modifier_name(s)) {
            *why = label + (is_switch_key(f) ? " 不支持单独使用这个键" : " 不能只用一个修饰键");
            return std::nullopt;
        }
        if (!valid_key_spec(s)) {
            *why = label + " 不是有效的快捷键";
            return std::nullopt;
        }
        if (is_global_key(f) && !has_chord_modifier(s)) {
            *why = label + " 需要带 Ctrl、Alt 等修饰键，或使用 F1～F12";
            return std::nullopt;
        }
        if (const char * fixed = fixed_key_use(f, s)) {
            *why = label + " 与“" + fixed + "”的按键相同";
            return std::nullopt;
        }
        return SettingVal::from_str(s);
    }
    if (f.type == Type::Bool) {
        if (v.kind == json::Value::Bool) return SettingVal::from_num(v.b ? 1.0 : 0.0);
        *why = label + " 须为开或关";
        return std::nullopt;
    }
    if (v.kind != json::Value::Number || !std::isfinite(v.num)) {
        *why = label + " 须为数字";
        return std::nullopt;
    }
    double x = v.num;
    if ((f.type == Type::Int || f.type == Type::Choice) && x != std::trunc(x)) {
        *why = label + " 须为整数";
        return std::nullopt;
    }
    if (x < f.min || x > f.max) {
        *why = label + " 须在 " + fmt_num(f.min) + " 到 " + fmt_num(f.max) + " 之间";
        return std::nullopt;
    }
    return SettingVal::from_num(x);
}

// ---------------------------------------------------------------- 接入
//
// suzu_settings.yaml 由方案 __patch 链直接引用（rime_ice.schema.yaml 里 rime_ice.custom 之后一项，
// Windows、macOS 打包时接好）。旧版在 rime_ice.custom.yaml 的 patch: 里加一行 __patch 引用它，
// 但嵌套在 patch 里的 __patch 会先把 "llm_rerank/unified/top_gate" 展开成 llm_rerank: {unified: {top_gate}}，
// 再整块替换方案里的 llm_rerank，其余默认项全丢（recent_boost_filter 同理）。所以这一行要删掉。

struct Dir {
    fs::path root;
    const Profile & p;
    fs::path custom() const { return root / (std::string(p.schema) + ".custom.yaml"); }
    fs::path settings() const { return root / p.file; }
    fs::path built() const { return root / "build" / (std::string(p.schema) + ".schema.yaml"); }
};

bool hook_present(const std::string & text) {
    static const std::regex kHookLine(R"re(^\s+__patch:\s*suzu_settings:/patch\??\s*$)re");
    for (const std::string & l : split_lines(text))
        if (std::regex_match(l, kHookLine)) return true;
    return false;
}

// 旧版设置页创建的整个文件
std::string legacy_created_file() { return std::string("# 由 Suzu 设置页创建\npatch:\n  ") + kHook + "\n"; }

// 去掉旧版接入行。返回 true 表示改了文件，需要重新部署
bool drop_legacy_hook(const Dir & d) {
    if (!d.p.legacy_hook) return false;
    std::string text;
    if (!read_file(d.custom(), &text) || !hook_present(text)) return false;
    std::error_code ec;
    if (text == legacy_created_file()) return fs::remove(d.custom(), ec) && !ec;

    fs::path backup = d.custom();
    backup += ".bak-before-settings";
    if (!fs::exists(backup, ec)) {
        std::ofstream b(backup, std::ios::binary);
        b << text;
        if (!b) return false;
    }
    static const std::regex kHookLine(R"re(^\s+__patch:\s*suzu_settings:/patch\??\s*$)re");
    static const std::regex kHookComment(R"re(^\s+# Suzu 设置页的覆盖值.*$)re");
    std::vector<std::string> out;
    for (const std::string & l : split_lines(text)) {
        if (!std::regex_match(l, kHookLine)) {
            out.push_back(l);
            continue;
        }
        if (!out.empty() && std::regex_match(out.back(), kHookComment)) out.pop_back();
        if (!out.empty() && strip(out.back()).empty()) out.pop_back();   // 旧版接入时多加的空行
    }
    std::string joined;
    for (const std::string & l : out) joined += l + "\n";
    return write_atomic(d.custom(), joined);
}

// ---------------------------------------------------------------- 覆盖值与生效值

std::map<std::string, SettingVal> read_fields(const fs::path & file, const std::string & prefix) {
    std::map<std::string, SettingVal> out;
    std::string text;
    if (!read_file(file, &text)) return out;
    auto flat = yaml_scalars(text);
    for (const Field & f : kFields) {
        auto it = flat.find(prefix + yaml_path(f));
        if (it == flat.end()) continue;
        if (auto v = parse_value(f, it->second)) out[f.path] = std::move(*v);
    }
    // 旧版没有单独保存开关，仅 fp=2 表示开启。
    if (auto it = out.find(kFuzzyPenalty); it != out.end())
        out.emplace(kFuzzySwitch, SettingVal::from_num(it->second.num == 2));
    return out;
}

std::map<std::string, SettingVal> read_overrides(const Dir & d) {
    return read_fields(d.settings(), "patch/");
}

std::map<std::string, SettingVal> read_effective(const Dir & d) {
    return read_fields(d.built(), "");
}

// YAML 单引号字符串：只需把 ' 写成 ''，反斜杠等原样保留
std::string yaml_sq(std::string_view s) {
    std::string o = "'";
    for (char c : s) {
        if (c == '\'') o += '\'';
        o += c;
    }
    return o + "'";
}

// 双拼方案补丁，与上游雾凇双拼方案的差异一致：拼写规则、编码显示、字母表，V 引导符号（v 在双拼里是声母或韵母键），
// 日期时间触发词改用全词。末尾的编译标记是列表，设置热更新只读平铺的标量，所以业务层要等重新部署后才切到双拼。
// raw_preedit：输入码显示按下的字母，不写展开成全拼的规则（空列表，覆盖方案里原有的规则）。
void write_shuangpin(const logic::shuangpin::SchemeDef & sp, bool algebra_started, bool raw_preedit,
                     std::string * text) {
    if (!algebra_started) *text += "  \"speller/algebra\":\n";
    for (size_t i = 0; i < sp.algebra_n; ++i) *text += "    - " + yaml_sq(sp.algebra[i]) + "\n";
    if (raw_preedit) {
        *text += "  \"translator/preedit_format\": []\n";
    } else {
        *text += "  \"translator/preedit_format\":\n";
        for (size_t i = 0; i < sp.preedit_n; ++i) *text += "    - " + yaml_sq(sp.preedit[i]) + "\n";
    }
    *text += "  \"speller/alphabet\": " + yaml_sq(sp.alphabet) + "\n";
    *text += "  \"recognizer/patterns/punct\": " + yaml_sq("^V([0-9]|10|[A-Za-z]+)$") + "\n";
    *text += "  \"punctuator/symbols\":\n    __include: symbols_caps_v:/symbols\n";
    static const char * const kDate[][2] = {{"date", "date"}, {"time", "time"},         {"week", "week"},
                                             {"datetime", "datetime"}, {"timestamp", "timestamp"},
                                             {"datezh", "datezh"}, {"dateen", "dateen"}};
    for (auto & kv : kDate) *text += std::string("  \"date_translator/") + kv[0] + "\": " + kv[1] + "\n";
    *text += "  \"lunar\": lunar\n";
    *text += std::string("  \"") + logic::shuangpin::kCompiledKey + "\":\n    - " + sp.id + "\n";
}

// 九键补丁：整段替换拼写规则（音对派生在前），字母表与始码加上 2～9，编译标记同样是列表，部署后业务层才切到九键。
// 保留候选的拼音注释（纠错组件默认清掉）：键盘按首选的拼音显示编码，数字串本身看不出拼的是什么
void write_t9(bool algebra_started, std::string * text) {
    if (!algebra_started) *text += "  \"speller/algebra\":\n";
    for (size_t i = 0; i < logic::t9::kAlgebraN; ++i) *text += "    - " + yaml_sq(logic::t9::kAlgebra[i]) + "\n";
    *text += "  \"speller/alphabet\": " + yaml_sq(logic::t9::kAlphabet) + "\n";
    *text += "  \"speller/initials\": " + yaml_sq(logic::t9::kInitials) + "\n";
    *text += "  \"translator/keep_comments\": true\n";
    *text += std::string("  \"") + logic::t9::kCompiledKey + "\":\n    - " + logic::t9::kCompiledValue + "\n";
}

bool write_overrides(const Dir & d, const std::map<std::string, SettingVal> & values) {
    std::string text = std::string("# 由 Suzu 设置页生成，请在设置页里修改。由 ") + d.p.schema +
                       ".schema.yaml 的 __patch 在 " + d.p.schema + ".custom 之后引用，优先于其中的同名设置。\npatch:\n";
    for (const Field & f : kFields) {
        auto it = values.find(f.path);
        if (it != values.end()) text += std::string("  \"") + yaml_path(f) + "\": " + fmt_yaml(f, it->second) + "\n";
    }
    // 仅追加到用户方案已有规则之后。先从 l 派生，再派生到 l，避免 n 和 r 间接互转。
    // 音对只在 AI 模糊音增强打开时生效，关着时只保存勾选状态。
    // 选了双拼时整段替换 speller/algebra：音对派生放在最前面，作用于全拼音节，再按方案规则转成双拼编码。
    const logic::shuangpin::SchemeDef * sp = nullptr;
    if (auto it = values.find(kShuangpinScheme); it != values.end())
        sp = logic::shuangpin::scheme_by_setting((int)it->second.num);
    // 九键只在 Android 生效，打开时不写双拼规则（双拼方案可能是从电脑同步来的，九键跟设备走）
    bool t9 = false;
    if (auto it = values.find(kT9Enabled); it != values.end()) t9 = d.p.android && it->second.num != 0;
    if (t9) sp = nullptr;
    auto fp = values.find(kFuzzySwitch);
    const bool fuzzy_on = fp != values.end() && fp->second.num != 0;
    bool started = false;
    auto append = [&](const char * pair, const char * rule) {
        if (!fuzzy_on) return;
        auto it = values.find(pair);
        if (it == values.end() || !it->second.num) return;
        if (!started) text += sp || t9 ? "  \"speller/algebra\":\n" : "  \"speller/algebra/+\":\n";
        started = true;
        text += std::string("    - derive/^") + rule + "/\n";
    };
    append("suzu_fuzzy/nl", "l/n");
    append("suzu_fuzzy/rl", "l/r");
    append("suzu_fuzzy/nl", "n/l");
    append("suzu_fuzzy/rl", "r/l");
    append("suzu_fuzzy/fh", "f/h");
    append("suzu_fuzzy/fh", "h/f");
    auto raw = values.find(kShuangpinRawPreedit);
    if (sp) write_shuangpin(*sp, started, raw != values.end() && raw->second.num != 0, &text);
    if (t9) write_t9(started, &text);
    return write_atomic(d.settings(), text);
}

std::mutex & write_mutex() {
    static std::mutex mu;
    return mu;
}

}  // namespace

const Profile kDesktop{"rime_ice", "suzu_settings.yaml", true, 1, 2};
const Profile kAndroid{"suzu", "suzu_rank.yaml", false, 0, 0, true};

std::string describe_json(const DeviceAvailability & av, const Profile & p) {
    std::string o = "[";
    bool first = true;
    for (const Field & f : kFields) {
        if (unlisted(f) || !on_platform(f, p) || (code_field(f) && av.code_schemes.empty())) continue;
        if (std::find(av.hidden.begin(), av.hidden.end(), f.path) != av.hidden.end()) continue;
        const char * help = f.help;
        bool available = true;
        for (const auto & u : av.unavailable) {
            if (u.first == f.path) {
                help = u.second.c_str();
                available = false;
            }
        }
        if (!first) o += ",";
        first = false;
        o += "{\"key\":" + json::quote(f.path) + ",\"group\":" + json::quote(f.group) +
             ",\"type\":" + json::quote(type_name(f.type)) + ",\"label\":" + json::quote(f.path == kShuangpinScheme && !av.code_schemes.empty() ? "输入方式" : f.label) +
             ",\"help\":" + json::quote(help) + ",\"default\":" + fmt_json(f, default_val(f, p));
        if (!available) o += ",\"available\":false";
        if (f.experimental) o += ",\"experimental\":true";
        if (f.safe) o += ",\"safe\":true";
        if (device_only(f)) o += ",\"device\":true";
        if (f.type == Type::Key && clearable(f)) o += ",\"clearable\":true";
        if (is_switch_key(f)) o += ",\"lone_modifier\":true";
        auto list = [&](const char * name, const char * items) {
            if (!items) return;
            o += std::string(",\"") + name + "\":[";
            const std::string s(items);
            for (size_t a = 0;;) {
                const size_t b = s.find('|', a);
                if (a) o += ",";
                o += json::quote(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
                if (b == std::string::npos) break;
                a = b + 1;
            }
            o += "]";
        };
        if (f.type == Type::Name) {
            std::string names = json::quote("不用形码"), values = json::quote(""), helps = json::quote(f.help);
            for (const auto & s : av.code_schemes) {
                names += "," + json::quote(s.name);
                values += "," + json::quote(s.id);
                helps += "," + json::quote(f.help + (s.pinyin_key ? std::string("忘了怎么打，按 ") + s.pinyin_key + " 再打拼音。" : std::string()));
            }
            o += ",\"options\":[" + names + "],\"values\":[" + values + "],\"option_help\":[" + helps + "]";
        }
        list("options", f.options);
        list("option_help", f.option_help);
        list("keys", f.keys);
        if (f.type == Type::Int || f.type == Type::Float || f.type == Type::Choice)
            o += ",\"min\":" + json::number(f.min) + ",\"max\":" + json::number(f.max) + ",\"step\":" + json::number(f.step);
        o += "}";
    }
    o += "]";
    return o;
}

bool read_bool(const std::string & user_data_dir, const char * path, bool def, const Profile & p) {
    Dir d{upath(user_data_dir), p};
    std::error_code ec;
    if (user_data_dir.empty() || !fs::is_directory(d.root, ec)) return def;
    const Field * f = find_field(path);
    SettingVal v = f ? default_val(*f, p) : SettingVal::from_num(def ? 1 : 0);
    auto over = read_overrides(d);
    if (auto it = over.find(path); it != over.end()) v = it->second;
    else {
        auto eff = read_effective(d);
        if (auto it2 = eff.find(path); it2 != eff.end()) v = it2->second;
    }
    return !v.is_str && v.num != 0;
}

SuzuStatus read_json(const std::string & user_data_dir, std::string * out_json, const Profile & p) {
    Dir d{upath(user_data_dir), p};
    std::error_code ec;
    if (!fs::is_directory(d.root, ec)) return SUZU_E_NOT_FOUND;
    auto over = read_overrides(d);
    auto eff = read_effective(d);
    std::string o = "{";
    bool first = true;
    for (const Field & f : kFields) {
        if (unlisted(f)) continue;
        SettingVal v = default_val(f, p);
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

SuzuStatus write_json(const std::string & user_data_dir, const std::string & changes_json, std::string * out_errors,
                      const Profile & p) {
    out_errors->clear();
    Dir d{upath(user_data_dir), p};
    std::error_code ec;
    if (!fs::is_directory(d.root, ec)) return SUZU_E_NOT_FOUND;

    std::vector<std::pair<std::string, json::Value>> changes;
    std::string perr;
    if (!json::parse_flat_object(changes_json, &changes, &perr)) return SUZU_E_INVALID_ARGUMENT;

    std::map<std::string, std::string> errors;
    std::map<std::string, SettingVal> clean;   // null = 显式写入默认值，覆盖 build 中的旧编译值
    for (auto & kv : changes) {
        const Field * f = find_field(kv.first);
        if (!f) {
            errors[kv.first] = "未知设置：" + kv.first;
            continue;
        }
        if (kv.second.kind == json::Value::Null) {
            clean[f->path] = default_val(*f, p);
            continue;
        }
        std::string why;
        if (auto v = check_value(*f, kv.second, &why)) clean[f->path] = std::move(*v);
        else errors[f->path] = why;
    }

    std::lock_guard<std::mutex> lk(write_mutex());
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
    // 切换增强继续套用旧预设，但只替换另一状态的预设值（开 3→2、关 2→3），用户自定的扣分保持不变。
    // 导入同时包含两项时，以明确的数值为准。
    if (auto it = clean.find(kFuzzySwitch); it != clean.end()) {
        if (!clean.count(kFuzzyPenalty)) {
            const bool on = it->second.num != 0;
            double cur = 3;
            if (auto o = values.find(kFuzzyPenalty); o != values.end()) cur = o->second.num;
            else {
                auto eff = read_effective(d);
                if (auto e2 = eff.find(kFuzzyPenalty); e2 != eff.end()) cur = e2->second.num;
            }
            if (cur == (on ? 3 : 2)) clean[kFuzzyPenalty] = SettingVal::from_num(on ? 2 : 3);
        }
    } else if (clean.count(kFuzzyPenalty) && !values.count(kFuzzySwitch))
        values[kFuzzySwitch] = SettingVal::from_num(read_bool(user_data_dir, kFuzzySwitch, false, p));
    for (auto & kv : clean) {
        values[kv.first] = kv.second;
    }
    // 快捷键不能与另一个快捷键相同（含同一个键的两种写法），只报这次改的那一项
    {
        auto eff = read_effective(d);
        std::map<std::string, const Field *> taken;   // 规范写法 → 没改的那一项
        auto key_of = [&](const Field & f) {
            if (auto it = values.find(f.path); it != values.end()) return it->second.str;
            if (auto it = eff.find(f.path); it != eff.end()) return it->second.str;
            return default_val(f, p).str;
        };
        for (const Field & f : kFields)
            if (f.type == Type::Key && !clean.count(f.path) && !key_of(f).empty()) taken.emplace(canonical_key(key_of(f)), &f);
        for (const Field & f : kFields) {
            if (f.type != Type::Key || !clean.count(f.path)) continue;
            if (key_of(f).empty()) continue;
            const std::string c = canonical_key(key_of(f));
            if (auto it = taken.find(c); it != taken.end())
                errors[f.path] = std::string(f.label) + " 与“" + it->second->label + "”的快捷键相同";
            else
                taken.emplace(c, &f);
        }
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
    }
    if (!write_overrides(d, values)) return SUZU_E_IO;
    drop_legacy_hook(d);
    return SUZU_OK;
}

bool init_mixed_mode(const std::string & user_data_dir, const Profile & p) {
    if (user_data_dir.empty()) return false;
    Dir d{upath(user_data_dir), p};
    std::error_code ec;
    // 新装首次启动时用户目录可能还没建，先建好再写，否则下次启动会被当成老用户
    if (!fs::is_directory(d.root, ec) && !fs::create_directories(d.root, ec)) return false;
    std::lock_guard<std::mutex> lk(write_mutex());
    auto values = read_overrides(d);
    if (values.count(kMixedMode)) return false;
    // 部署过（有编译产物或 Rime 首次部署写的 installation.yaml）说明升级前就在用：桌面老用户沿用“大小写”，
    // 新装写本端默认值（桌面仅大写开头）。Android 设置页没有这一项，新老用户都写关闭。新装也要写下来，否则下次启动有了这些文件，会被当成老用户
    const bool existing = fs::exists(d.built(), ec) || fs::exists(d.root / "installation.yaml", ec);
    values[kMixedMode] = SettingVal::from_num(existing ? p.mixed_mode_existing : p.mixed_mode_default);
    return write_overrides(d, values);
}

bool migrate(const std::string & user_data_dir) {
    init_mixed_mode(user_data_dir, kDesktop);   // 覆盖值文件由核心热重载，不必为它重新部署
    std::lock_guard<std::mutex> lk(write_mutex());
    return drop_legacy_hook(Dir{upath(user_data_dir), kDesktop});
}

}  // namespace suzu::input::settings
