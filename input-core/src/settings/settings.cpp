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

#include "util/json_lite.h"

namespace fs = std::filesystem;

namespace suzu::input::settings {

namespace {

const char * const kHook = "__patch: suzu_settings:/patch?";

enum class Type { Bool, Int, Float, Key, Choice };   // Choice：取值是选项下标（整数），设置页显示成下拉框

struct SettingVal {
    double num = 0;
    std::string str;
    bool is_str = false;
    static SettingVal from_num(double v) { return SettingVal{v, {}, false}; }
    static SettingVal from_str(std::string s) { return SettingVal{0, std::move(s), true}; }
};

struct Field {
    const char * group;
    const char * path;
    Type type;
    double min, max, step;
    double def;          // Bool 时 0 或 1
    const char * label;
    const char * help;
    bool safe = false;   // 开关类、改了不影响排序准确率：设置应用里放在不加锁的“输入功能”页
    const char * def_str = nullptr;  // Type::Key 默认值
    bool experimental = false;       // 实验功能：设置应用在卡片左侧加橙色标记
    const char * options = nullptr;      // Type::Choice 的选项文字，按下标用 | 分隔
    const char * option_help = nullptr;  // Type::Choice 各选项的说明，与 options 一一对应，设置页按当前选项显示
};

// 最初与 suzu_settings.py 的 FIELDS 一致，之后新增的项只在这里（独立客户端的设置应用读这张表）。默认值取 rime-suzu 的 rime_ice.custom.yaml
// 与 Lua 里的默认值，只在用户目录还没有编译产物时使用
// 设置 API 的旧 fp 键是布尔值，保留它以兼容设置备份和音对部署判断。
// 文件中的 fp 始终是排序实际读取的数值，另存开关，避免调整扣分时改变拼写规则。
constexpr char kFuzzySwitch[] = "llm_rerank/unified/fp";
constexpr char kFuzzyPenalty[] = "suzu_ai/fuzzy_penalty";
constexpr char kFuzzyEnabledYaml[] = "suzu_fuzzy/enabled";
// 中英混输模式：0 关闭，1 仅大写开头，2 大小写。新装取本端默认值（Profile::mixed_mode_default）；升级前就在用的用户首次启动时写 2，保持原来的行为
constexpr char kMixedMode[] = "llm_rerank/mixed_mode";
const char * yaml_path(const Field & f) {
    if (f.path == kFuzzySwitch) return kFuzzyEnabledYaml;
    if (f.path == kFuzzyPenalty) return kFuzzySwitch;
    return f.path;
}

const Field kFields[] = {
    {"模糊音", kFuzzySwitch, Type::Bool, 0, 0, 0, 0, "AI 模糊音增强",
     "开启时把默认扣分 3 改为 2，关闭时把 2 改回 3；在“AI 与排序”中自定的其他扣分不受影响。", true},
    {"模糊音", "suzu_fuzzy/nl", Type::Bool, 0, 0, 0, 0, "n ↔ l",
     "允许混用声母 n 和 l。开启 AI 模糊音增强后生效。", true},
    {"模糊音", "suzu_fuzzy/rl", Type::Bool, 0, 0, 0, 0, "r ↔ l",
     "允许混用声母 r 和 l。开启 AI 模糊音增强后生效。", true},
    {"模糊音", "suzu_fuzzy/fh", Type::Bool, 0, 0, 0, 0, "f ↔ h",
     "允许混用声母 f 和 h。开启 AI 模糊音增强后生效。", true},
    {"AI 排序", kFuzzyPenalty, Type::Float, 0, 10, 0.1, 3, "模糊音候选扣分",
     "默认 3。数值越小，模糊音候选越靠前。设为 0 只关闭扣分，保留模糊音匹配。"},
    {"AI 排序", "llm_rerank/unified/top_gate", Type::Float, 0, 10, 0.1, 1.5, "首位门控",
     "数值越大，AI 越倾向于保留原首选。0 为关闭。有上文且候选不超过 3 个字时改用短词首位门控。"},
    {"AI 排序", "llm_rerank/unified/short_gate", Type::Float, 0, 10, 0.1, 2.5, "短词首位门控",
     "有上文且候选不超过 3 个字时的首位门控。数值越大，AI 越倾向于保留原首选。0 为关闭。"},
    {"AI 排序", "llm_rerank/unified/alpha", Type::Float, 0, 2, 0.01, 0.05, "名次先验系数",
     "数值越大，候选排序越倾向于词库原有顺序。"},
    {"AI 排序", "llm_rerank/max_candidates", Type::Int, 2, 20, 1, 10, "词语重排候选数",
     "参与 AI 评分与重排的词语候选数量，不影响整句候选数量。"},
    {"AI 排序", "llm_rerank/unified/stick", Type::Float, 0, 5, 0.1, 1.5, "前缀稳定性",
     "数值越大，连续输入时首选候选的前段越稳定。0 为关闭。"},
    {"AI 排序", "llm_rerank/long_sentence_keep", Type::Int, 0, 10, 1, 2, "长句候选上限",
     "限制 6 字及以上整句候选的显示数量。0 为不限。"},
    // 统一排序读 unified/pg、unified/fb；llm_rerank/pair_gamma、freq_beta 是旧排序的键，统一排序不读
    {"个人习惯", "llm_rerank/unified/pg", Type::Float, 0, 5, 0.1, 1.5, "个人词对系数",
     "数值越大，常用的前后词搭配越靠前。0 为关闭。"},
    {"个人习惯", "llm_rerank/unified/fb", Type::Float, 0, 5, 0.1, 0, "词频系数",
     "数值越大，本次会话中使用过的词语越容易排在前面。0 为关闭。"},
    {"个人习惯", "suzu_personal/recent", Type::Bool, 0, 0, 0, 1, "最近使用优先",
     "最近上屏过的词排得更靠前。关闭后不再记录最近用过的词。", true},
    {"个人习惯", "suzu_personal/pairs", Type::Bool, 0, 0, 0, 1, "个人词对",
     "常用的前后词搭配再次出现时排得更靠前。关闭后不再记录新的搭配。", true},
    {"个人习惯", "suzu_personal/corr", Type::Bool, 0, 0, 0, 1, "纠错记忆",
     "前一个词和拼音相同时，优先显示你上次选过的词。", true},
    {"最近用过的词", "recent_boost_filter/idx", Type::Int, 2, 9, 1, 2, "提升到第几位",
     "最近用过的词提升到的位置。首位留给词库和 AI 排序。"},
    {"最近用过的词", "recent_boost_filter/window_hours", Type::Int, 1, 720, 1, 72, "时间窗口（小时）",
     "多少小时内用过的词算作最近用过。"},
    {"最近用过的词", "recent_boost_filter/max_boost", Type::Int, 0, 5, 1, 2, "最多提升几个词",
     "每次最多提升的词数。0 为不提升。"},
    {"最近用过的词", "recent_boost_filter/min_pair", Type::Float, 0, 10, 0.1, 1.5, "词对提升阈值",
     "词对计数达到该值才提升。重复出现约两次可达 1.5。"},
    {"最近用过的词", "recent_boost_filter/undo_seconds", Type::Int, 0, 10, 1, 3, "退格撤回时限（秒）",
     "上屏后在指定时间内退格，撤销本次选词产生的学习记录。0 为关闭。"},
    {"输入编辑", "suzu_fix/cursor_swap", Type::Bool, 0, 0, 0, 1, "光标换词",
     "移动光标至已输入的文字，结合语境提供同音替换候选。", true},
    {"输入编辑", "suzu_fix/hint", Type::Bool, 0, 0, 0, 1, "选错修正提示",
     "上屏后停顿片刻，工具栏提示“A → B”，点按才替换。", true},
    {"输入编辑", "suzu_fix/hint_pause", Type::Float, 0.5, 5, 0.5, 1.5, "修正提示停顿（秒）",
     "上屏后停顿多久显示修正提示。数值越小，提示出现得越早。", true},
    {"输入编辑", "llm_rerank/typo", Type::Bool, 0, 0, 0, 1, "误触纠错",
     "误触相邻按键或把相邻字母打反时，AI 会结合语境判断并优先显示更合理的纠错结果。", true},
    {"中英混输", kMixedMode, Type::Choice, 0, 2, 1, 1, "混输模式", "", true, nullptr, false, "关闭|仅大写开头|大小写",
     "关闭：不识别拼音中混入的英文单词。|仅大写开头：识别以大写字母开头的英文单词，如 Claude。|"
     "大小写：识别大小写英文单词，如 Claude、bug，偶尔可能将拼音误识别为英文。"},
    // 只作用于小写混输：混输模式不是“大小写”时设置页置灰，说明不提这一点
    {"中英混输", "llm_rerank/mixed_ambiguous", Type::Bool, 0, 0, 0, 0, "增强英文识别",
     "识别容易与拼音混淆的英文单词，可能增加输入延迟。", true},
    {"AI 重排", "llm_rerank/stage2", Type::Bool, 0, 0, 0, 1, "长句嵌套推理",
     "将前段推理结果纳入上文，对剩余拼音进行二次推理，补充更符合语境的整句候选。", true},
    {"AI 重排", "llm_rerank/generate", Type::Bool, 0, 0, 0, 1, "AI 候选生成",
     "输入简拼时，通过模型补充原有候选中未出现的词语。", true},
    {"AI 重排", "llm_rerank/lattice_async", Type::Bool, 0, 0, 0, 1, "长句异步补刷",
     "长句的整句候选在时限内没算完时，后台继续计算，算完后自动刷新候选。", true},
    {"AI 重排", "suzu_ai/crash_breaker", Type::Bool, 0, 0, 0, 0, "崩溃保护",
     "AI 重排开启时，输入法连续崩溃 3 次就停用 AI 重排，直到在菜单里手动恢复。", true},
    // 只有编入 GPU 后端的构建才列出；设备不满足要求时说明由 c_api 换掉（见 DeviceAvailability）
    {"AI 重排", kHwAccelPath, Type::Bool, 0, 0, 0, 0, "GPU 加速",
     "使用独立显卡降低 AI 推理延迟（最高可降低约 50%），会占用部分显存。若加速效果不佳，将自动切换至 CPU。",
     true, nullptr, true},
    {"候选显示", "emoji_defer_filter/min_position", Type::Int, 0, 20, 1, 5, "Emoji 推迟位置",
     "将 Emoji 排在指定数量的文字候选之后，设为 0 时不调整位置。", true},
    {"快捷键", "key_binder/drop_cand", Type::Key, 0, 0, 0, 0, "删词",
     "高亮的候选以后不再出现。", true, "Control+d"},
    {"快捷键", "key_binder/hide_cand", Type::Key, 0, 0, 0, 0, "隐藏",
     "高亮的候选在这个拼音下不再出现，其他拼音照常。", true, "Control+x"},
    {"快捷键", "key_binder/turn_down_cand", Type::Key, 0, 0, 0, 0, "候选词降频",
     "将指定候选词降至第 4 位或更后。", true, "Control+j"},
    {"快捷键", "key_binder/pin_cand", Type::Key, 0, 0, 0, 0, "置顶",
     "高亮的候选在这个拼音下固定为首选，AI 排序不再改动；再按一次取消。", true, "Control+t"},
    // 雾凇的 editor 把 Control+Delete 绑到 delete_candidate；改了键时由 native/session.cpp 换成 Control+Delete 交给 Rime
    {"快捷键", "key_binder/delete_candidate", Type::Key, 0, 0, 0, 0, "删除学到的词",
     "从用户词库删除高亮的候选，或降低它的词频。", true, "Control+Delete"},
    {"快捷键", "key_binder/select_first_character", Type::Key, 0, 0, 0, 0, "以词定字（首字）",
     "上屏高亮候选的第一个字。", true, "bracketleft"},
    {"快捷键", "key_binder/select_last_character", Type::Key, 0, 0, 0, 0, "以词定字（末字）",
     "上屏高亮候选的最后一个字。", true, "bracketright"},
    // 以下随时可按（不输入时也生效），由 input-core 的原生按键入口处理（见 native/session.cpp 的 global_hotkey）
    {"快捷键", "key_binder/toggle_ascii_punct", Type::Key, 0, 0, 0, 0, "中英标点",
     "切换中文标点与英文标点。", true, "Control+Shift+3"},
    {"快捷键", "key_binder/toggle_traditionalization", Type::Key, 0, 0, 0, 0, "简繁切换",
     "切换简体与繁体输出。", true, "Control+Shift+4"},
    {"快捷键", "key_binder/toggle_ai_rerank", Type::Key, 0, 0, 0, 0, "AI 排序开关",
     "只对当前输入框临时开关 AI 排序。", true, "Control+Shift+5"},
    {"快捷键", "key_binder/switcher", Type::Key, 0, 0, 0, 0, "方案菜单",
     "打开方案菜单，切换中英、全半角、简繁等。F4 也可打开。", true, "Control+Alt+grave"},
};

// 只在一端有的功能：快捷键、崩溃保护、GPU 加速只在桌面端；中英混输在手机上不方便按 Shift，Android 固定关闭、不列出；
// 选错修正提示是 Android 工具栏的功能
enum class Platform { All, Desktop, Android };
Platform field_platform(const Field & f) {
    const std::string_view p(f.path);
    if (p.rfind("key_binder/", 0) == 0 || p == "suzu_ai/crash_breaker" || p == kHwAccelPath || p == kMixedMode ||
        p == "llm_rerank/mixed_ambiguous")
        return Platform::Desktop;
    if (p.rfind("suzu_fix/hint", 0) == 0) return Platform::Android;
    return Platform::All;
}
bool on_platform(const Field & f, const Profile & p) {
    const Platform at = field_platform(f);
    return at == Platform::All || (at == Platform::Android) == p.android;
}
// 跟设备走的字段：设置备份与设备同步不带
bool device_only(const Field & f) { return std::string_view(f.path) == kHwAccelPath; }

// 随时可按的快捷键：必须带 Ctrl、Alt 或 Win，或者是 F1～F12，否则会吞掉正常打字的键
bool is_global_key(const Field & f) {
    return std::string_view(f.path).rfind("key_binder/toggle_", 0) == 0 ||
           std::string_view(f.path) == "key_binder/switcher";
}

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
        case Type::Choice: return "choice";
    }
    return "float";
}

SettingVal default_val(const Field & f, const Profile & p) {
    if (f.type == Type::Key) return SettingVal::from_str(f.def_str ? f.def_str : "");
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
        {"Control+space", "系统切换输入法"}, {"F4", "方案菜单"},
    };
    const bool switcher = std::string_view(f.path) == "key_binder/switcher";
    for (const auto & k : kFixed) {
        if (canonical_key(k.first) != c) continue;
        if (switcher && std::string_view(k.second) == "方案菜单") return nullptr;
        return k.second;
    }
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

// 字符串转成字段的值；格式不对返回空
std::optional<SettingVal> parse_value(const Field & f, const std::string & raw) {
    std::string s = strip(raw);
    if (f.type == Type::Key) {
        if (!valid_key_spec(s)) return std::nullopt;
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
    if (f.type == Type::Key) return json::quote(v.str);
    if (f.type == Type::Bool) return v.num != 0 ? "true" : "false";
    if (f.type == Type::Int || f.type == Type::Choice) return std::to_string((long long)v.num);
    double r = std::round(v.num * 1e6) / 1e6;   // 与 Python 的 repr(round(v, 6)) 一致
    std::string s = json::number(r);
    if (s.find_first_of(".en") == std::string::npos) s += ".0";
    return s;
}

std::string fmt_json(const Field & f, const SettingVal & v) {
    if (f.type == Type::Key) return json::quote(v.str);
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
    if (f.type == Type::Key) {
        if (v.kind != json::Value::String) {
            *why = label + " 须为快捷键字符串";
            return std::nullopt;
        }
        std::string s = strip(v.str);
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

bool write_overrides(const Dir & d, const std::map<std::string, SettingVal> & values) {
    std::string text = std::string("# 由 Suzu 设置页生成，请在设置页里修改。由 ") + d.p.schema +
                       ".schema.yaml 的 __patch 在 " + d.p.schema + ".custom 之后引用，优先于其中的同名设置。\npatch:\n";
    for (const Field & f : kFields) {
        auto it = values.find(f.path);
        if (it != values.end()) text += std::string("  \"") + yaml_path(f) + "\": " + fmt_yaml(f, it->second) + "\n";
    }
    // 仅追加到用户方案已有规则之后。先从 l 派生，再派生到 l，避免 n 和 r 间接互转。
    // 音对只在 AI 模糊音增强打开时生效，关着时只保存勾选状态。
    auto fp = values.find(kFuzzySwitch);
    const bool fuzzy_on = fp != values.end() && fp->second.num != 0;
    bool started = false;
    auto append = [&](const char * pair, const char * rule) {
        if (!fuzzy_on) return;
        auto it = values.find(pair);
        if (it == values.end() || !it->second.num) return;
        if (!started) text += "  \"speller/algebra/+\":\n";
        started = true;
        text += std::string("    - derive/^") + rule + "/\n";
    };
    append("suzu_fuzzy/nl", "l/n");
    append("suzu_fuzzy/rl", "l/r");
    append("suzu_fuzzy/nl", "n/l");
    append("suzu_fuzzy/rl", "r/l");
    append("suzu_fuzzy/fh", "f/h");
    append("suzu_fuzzy/fh", "h/f");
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
        if (!on_platform(f, p)) continue;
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
             ",\"type\":" + json::quote(type_name(f.type)) + ",\"label\":" + json::quote(f.label) +
             ",\"help\":" + json::quote(help) + ",\"default\":" + fmt_json(f, default_val(f, p));
        if (!available) o += ",\"available\":false";
        if (f.experimental) o += ",\"experimental\":true";
        if (f.safe) o += ",\"safe\":true";
        if (device_only(f)) o += ",\"device\":true";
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
        list("options", f.options);
        list("option_help", f.option_help);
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
            if (f.type == Type::Key && !clean.count(f.path)) taken.emplace(canonical_key(key_of(f)), &f);
        for (const Field & f : kFields) {
            if (f.type != Type::Key || !clean.count(f.path)) continue;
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
