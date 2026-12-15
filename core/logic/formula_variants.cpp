#include "logic/formula_variants.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <unordered_set>

#include "logic/clock.h"
#include "logic/json.h"
#include "logic/utf8.h"

namespace suzu::logic {

namespace {

// 判断是否为汉字码点（基本区 + 扩展 A + 兼容汉字 + 扩展 B~F）
bool is_han_cp(uint32_t cp) {
    return (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF) ||
           (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0x20000 && cp <= 0x2FA1F);
}

bool is_all_han(std::string_view s, std::vector<uint32_t> * cps_out = nullptr) {
    std::vector<uint32_t> cps;
    if (!utf8_decode(s, cps) || cps.empty()) return false;
    for (uint32_t cp : cps) {
        if (!is_han_cp(cp)) return false;
    }
    if (cps_out) *cps_out = std::move(cps);
    return true;
}

bool has_forbidden_control_chars(std::string_view s, bool allow_newlines) {
    for (unsigned char c : s) {
        if (c == 0x7F) return true;
        if (c < 0x20) {
            if (allow_newlines && (c == '\n' || c == '\r' || c == '\t')) continue;
            return true;
        }
    }
    return false;
}

std::string_view trim_sv(std::string_view s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) --e;
    return s.substr(b, e - b);
}

// 去掉行尾注释（尊重单双引号内的 #）
std::string_view strip_yaml_comment(std::string_view line) {
    bool in_sq = false, in_dq = false, esc = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (esc) { esc = false; continue; }
        if (in_dq && c == '\\') { esc = true; continue; }
        if (!in_dq && c == '\'') { in_sq = !in_sq; continue; }
        if (!in_sq && c == '"') { in_dq = !in_dq; continue; }
        if (!in_sq && !in_dq && c == '#') {
            if (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t') {
                return line.substr(0, i);
            }
        }
    }
    return line;
}

// 校验并解包受限 YAML 标量（拒绝自定义标签 !tag 和锚点/别名 &/*）
bool parse_yaml_scalar(std::string_view raw, std::string & out, std::string & err_code, std::string & err_msg) {
    raw = trim_sv(raw);
    if (raw.empty()) {
        out.clear();
        return true;
    }
    if (raw[0] == '!') {
        err_code = "yaml_tag_forbidden";
        err_msg = "不允许使用 YAML 自定义标签";
        return false;
    }
    if (raw[0] == '&' || raw[0] == '*') {
        err_code = "yaml_alias_forbidden";
        err_msg = "不允许使用 YAML 锚点或别名扩展";
        return false;
    }
    if (raw[0] == '"') {
        if (raw.size() < 2 || raw.back() != '"') {
            err_code = "yaml_unclosed_quote";
            err_msg = "双引号未闭合";
            return false;
        }
        std::string res;
        res.reserve(raw.size() - 2);
        for (size_t i = 1; i + 1 < raw.size(); ++i) {
            char c = raw[i];
            if (c == '\\') {
                if (i + 2 >= raw.size()) {
                    err_code = "yaml_bad_escape";
                    err_msg = "无效的转义字符";
                    return false;
                }
                char n = raw[++i];
                switch (n) {
                    case '"': res.push_back('"'); break;
                    case '\\': res.push_back('\\'); break;
                    case 't': res.push_back('\t'); break;
                    case 'n':
                    case 'r':
                        err_code = "control_char";
                        err_msg = "规则值中不允许换行控制字符";
                        return false;
                    default:
                        err_code = "yaml_bad_escape";
                        err_msg = "不支持的转义序列";
                        return false;
                }
            } else {
                res.push_back(c);
            }
        }
        if (has_forbidden_control_chars(res, false)) {
            err_code = "control_char";
            err_msg = "包含非法控制字符";
            return false;
        }
        out = std::move(res);
        return true;
    }
    if (raw[0] == '\'') {
        if (raw.size() < 2 || raw.back() != '\'') {
            err_code = "yaml_unclosed_quote";
            err_msg = "单引号未闭合";
            return false;
        }
        std::string res;
        res.reserve(raw.size() - 2);
        for (size_t i = 1; i + 1 < raw.size(); ++i) {
            if (raw[i] == '\'' && i + 2 < raw.size() && raw[i + 1] == '\'') {
                res.push_back('\'');
                ++i;
            } else {
                res.push_back(raw[i]);
            }
        }
        if (has_forbidden_control_chars(res, false)) {
            err_code = "control_char";
            err_msg = "包含非法控制字符";
            return false;
        }
        out = std::move(res);
        return true;
    }
    // 无引号标量
    if (has_forbidden_control_chars(raw, false)) {
        err_code = "control_char";
        err_msg = "包含非法控制字符";
        return false;
    }
    out.assign(raw.data(), raw.size());
    return true;
}

// 切分流式列表 [...] 中的顶层逗号分隔项（支持嵌套 [] 和引号）
bool split_flow_items(std::string_view inside, std::vector<std::string_view> & items,
                      std::string & err_code, std::string & err_msg) {
    items.clear();
    int depth = 0;
    bool in_sq = false, in_dq = false, esc = false;
    size_t start = 0;
    for (size_t i = 0; i < inside.size(); ++i) {
        char c = inside[i];
        if (esc) { esc = false; continue; }
        if (in_dq && c == '\\') { esc = true; continue; }
        if (!in_dq && c == '\'') { in_sq = !in_sq; continue; }
        if (!in_sq && c == '"') { in_dq = !in_dq; continue; }
        if (in_sq || in_dq) continue;
        if (c == '[' || c == '{') {
            depth++;
        } else if (c == ']' || c == '}') {
            depth--;
            if (depth < 0) {
                err_code = "yaml_syntax";
                err_msg = "括号不匹配";
                return false;
            }
        } else if (c == ',' && depth == 0) {
            items.push_back(trim_sv(inside.substr(start, i - start)));
            start = i + 1;
        }
    }
    if (in_sq || in_dq || depth != 0) {
        err_code = "yaml_syntax";
        err_msg = "列表括号或引号未闭合";
        return false;
    }
    std::string_view tail = trim_sv(inside.substr(start));
    if (!tail.empty() || !items.empty()) {
        if (!tail.empty()) items.push_back(tail);
    }
    return true;
}

// 解析单条词集二元组 [词, 读音]
bool parse_set_pair(std::string_view raw, std::string & word, std::string & spelling,
                    std::string & err_code, std::string & err_msg) {
    raw = trim_sv(raw);
    if (raw.size() < 2 || raw.front() != '[' || raw.back() != ']') {
        err_code = "yaml_set_entry";
        err_msg = "词集条目必须为 [汉字, 读音] 格式";
        return false;
    }
    std::vector<std::string_view> parts;
    if (!split_flow_items(raw.substr(1, raw.size() - 2), parts, err_code, err_msg)) return false;
    if (parts.size() != 2) {
        err_code = "yaml_set_entry";
        err_msg = "词集条目必须恰好包含 2 项：[汉字, 读音]";
        return false;
    }
    if (!parse_yaml_scalar(parts[0], word, err_code, err_msg)) return false;
    if (!parse_yaml_scalar(parts[1], spelling, err_code, err_msg)) return false;
    return true;
}

// 按空白拆分音节
std::vector<std::string> split_ws(std::string_view s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        if (i >= s.size()) break;
        size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t') ++j;
        out.emplace_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

std::string join_syllables(const std::vector<std::string> & syls, const char * sep) {
    std::string out;
    for (size_t i = 0; i < syls.size(); ++i) {
        if (i > 0) out += sep;
        out += syls[i];
    }
    return out;
}

// 模板展开：仅支持 {1}、{2}，一次替换不递归。返回 false 表示存在非法或越界占位符
bool expand_template(std::string_view tmpl, const std::vector<std::string> & args,
                     bool allow_placeholders, std::string & out,
                     std::string & err_code, std::string & err_msg) {
    out.clear();
    out.reserve(tmpl.size() + 16);
    for (size_t i = 0; i < tmpl.size(); ++i) {
        if (tmpl[i] == '{') {
            if (!allow_placeholders) {
                err_code = "unexpected_placeholder";
                err_msg = "无词集来源的规则不允许使用变量占位符";
                return false;
            }
            size_t close = tmpl.find('}', i + 1);
            if (close == std::string_view::npos) {
                err_code = "invalid_placeholder";
                err_msg = "模板中的花括号未闭合";
                return false;
            }
            std::string_view tok = tmpl.substr(i + 1, close - i - 1);
            if (tok == "1") {
                if (args.size() < 1) {
                    err_code = "placeholder_out_of_range";
                    err_msg = "变量 {1} 超出源词字数范围";
                    return false;
                }
                out += args[0];
            } else if (tok == "2") {
                if (args.size() < 2) {
                    err_code = "placeholder_out_of_range";
                    err_msg = "变量 {2} 超出源词字数范围（单字词只能用 {1}）";
                    return false;
                }
                out += args[1];
            } else {
                err_code = "placeholder_out_of_range";
                err_msg = "仅支持 {1} 和 {2} 变量占位符";
                return false;
            }
            i = close;
        } else if (tmpl[i] == '}') {
            err_code = "invalid_placeholder";
            err_msg = "模板中存在多余的右花括号";
            return false;
        } else {
            out.push_back(tmpl[i]);
        }
    }
    return true;
}

// 标准汉语拼音全拼音节集合
const std::unordered_set<std::string_view> & valid_syllables() {
    static const std::unordered_set<std::string_view> kSet = {
        "a", "ai", "an", "ang", "ao",
        "ba", "bai", "ban", "bang", "bao", "bei", "ben", "beng", "bi", "bian", "biao", "bie", "bin", "bing", "bo", "bu",
        "ca", "cai", "can", "cang", "cao", "ce", "cei", "cen", "ceng", "cha", "chai", "chan", "chang", "chao", "che",
        "chen", "cheng", "chi", "chong", "chou", "chu", "chua", "chuai", "chuan", "chuang", "chui", "chun", "chuo",
        "ci", "cong", "cou", "cu", "cuan", "cui", "cun", "cuo",
        "da", "dai", "dan", "dang", "dao", "de", "dei", "den", "deng", "di", "dia", "dian", "diao", "die", "ding",
        "diu", "dong", "dou", "du", "duan", "dui", "dun", "duo",
        "e", "ei", "en", "eng", "er",
        "fa", "fan", "fang", "fei", "fen", "feng", "fiao", "fo", "fou", "fu",
        "ga", "gai", "gan", "gang", "gao", "ge", "gei", "gen", "geng", "gong", "gou", "gu", "gua", "guai", "guan",
        "guang", "gui", "gun", "guo",
        "ha", "hai", "han", "hang", "hao", "he", "hei", "hen", "heng", "hm", "hng", "hong", "hou", "hu", "hua", "huai",
        "huan", "huang", "hui", "hun", "huo",
        "ji", "jia", "jian", "jiang", "jiao", "jie", "jin", "jing", "jiong", "jiu", "ju", "juan", "jue", "jun",
        "ka", "kai", "kan", "kang", "kao", "ke", "kei", "ken", "keng", "kong", "kou", "ku", "kua", "kuai", "kuan",
        "kuang", "kui", "kun", "kuo",
        "la", "lai", "lan", "lang", "lao", "le", "lei", "leng", "li", "lia", "lian", "liang", "liao", "lie", "lin",
        "ling", "liu", "lo", "long", "lou", "lu", "luan", "lue", "lun", "luo", "lv", "lve",
        "m", "ma", "mai", "man", "mang", "mao", "me", "mei", "men", "meng", "mi", "mian", "miao", "mie", "min", "ming",
        "miu", "mo", "mou", "mu",
        "n", "na", "nai", "nan", "nang", "nao", "ne", "nei", "nen", "neng", "ng", "ni", "nian", "niang", "niao", "nie",
        "nin", "ning", "niu", "nong", "nou", "nu", "nuan", "nue", "nun", "nuo", "nv", "nve",
        "o", "ou",
        "pa", "pai", "pan", "pang", "pao", "pei", "pen", "peng", "pi", "pian", "piao", "pie", "pin", "ping", "po",
        "pou", "pu",
        "qi", "qia", "qian", "qiang", "qiao", "qie", "qin", "qing", "qiong", "qiu", "qu", "quan", "que", "qun",
        "ran", "rang", "rao", "re", "ren", "reng", "ri", "rong", "rou", "ru", "rua", "ruan", "rui", "run", "ruo",
        "sa", "sai", "san", "sang", "sao", "se", "sei", "sen", "seng", "sha", "shai", "shan", "shang", "shao", "she",
        "shei", "shen", "sheng", "shi", "shou", "shu", "shua", "shuai", "shuan", "shuang", "shui", "shun", "shuo",
        "si", "song", "sou", "su", "suan", "sui", "sun", "suo",
        "ta", "tai", "tan", "tang", "tao", "te", "tei", "teng", "ti", "tian", "tiao", "tie", "ting", "tong", "tou",
        "tu", "tuan", "tui", "tun", "tuo",
        "wa", "wai", "wan", "wang", "wei", "wen", "weng", "wo", "wu",
        "xi", "xia", "xian", "xiang", "xiao", "xie", "xin", "xing", "xiong", "xiu", "xu", "xuan", "xue", "xun",
        "ya", "yan", "yang", "yao", "ye", "yi", "yin", "ying", "yo", "yong", "you", "yu", "yuan", "yue", "yun",
        "za", "zai", "zan", "zang", "zao", "ze", "zei", "zen", "zeng", "zha", "zhai", "zhan", "zhang", "zhao", "zhe",
        "zhei", "zhen", "zheng", "zhi", "zhong", "zhou", "zhu", "zhua", "zhuai", "zhuan", "zhuang", "zhui", "zhun",
        "zhuo", "zi", "zong", "zou", "zu", "zuan", "zui", "zun", "zuo",
    };
    return kSet;
}

// 解析输入为紧缩小写拼音 + 显式隔音边界位置集合（边界位置落在紧缩串 [1, compact.size()-1]）。
// 遇到非法字符、首尾分隔符、连续分隔符返回 false。
bool parse_raw_pinyin_input(std::string_view raw, std::string & compact, std::vector<size_t> & explicit_cuts) {
    compact.clear();
    explicit_cuts.clear();
    if (raw.empty()) return false;
    bool prev_sep = true;  // 禁止开头分隔符
    for (size_t i = 0; i < raw.size(); ++i) {
        char c = raw[i];
        if (c >= 'a' && c <= 'z') {
            compact.push_back(c);
            prev_sep = false;
        } else if (c == '\'' || c == ' ') {
            if (prev_sep) return false;  // 开头或连续分隔符
            explicit_cuts.push_back(compact.size());
            prev_sep = true;
        } else {
            return false;
        }
    }
    if (prev_sep || compact.empty()) return false;  // 结尾分隔符或空
    return true;
}

struct ParsedSetItem {
    std::string word;
    std::string spelling_raw;
    std::vector<std::string> chars;
    std::vector<std::string> syllables;
    int line = 0;
};

struct ParsedRule {
    int line = 0;
    std::string id;
    std::string name;
    std::string inverse;
    std::string source;
    std::string form;
    std::string spelling;
    std::string context;
    bool enabled = true;
    bool has_id = false;
    bool has_inverse = false;
    bool has_source = false;
    bool has_form = false;
    bool has_spelling = false;
    bool has_context = false;
};

// 生成可逆模板对应的表面词
std::string apply_inverse_surface(const FormulaInverseRule & rule, const std::string & source_word) {
    auto ch = utf8_chars(source_word);
    if (ch.size() != 2) return {};
    if (rule.kind == FormulaInverseKind::AAYouBB) {
        return ch[0] + ch[0] + "又" + ch[1] + ch[1];
    }
    if (rule.kind == FormulaInverseKind::AABB) {
        return ch[0] + ch[0] + ch[1] + ch[1];
    }
    if (rule.kind == FormulaInverseKind::Custom) {
        std::string out, ec, em;
        if (expand_template(rule.form_template, ch, /*allow_placeholders=*/true, out, ec, em)) {
            return out;
        }
    }
    return {};
}

// 针对自定义可逆规则（含 {1}、{2} 与固定音节）按切分位置升序枚举合法 (A, B) 切分
std::vector<InverseSplit> enumerate_custom_inverse_splits(std::string_view raw_input,
                                                          const std::vector<std::string> & tokens,
                                                          int max_splits) {
    std::vector<InverseSplit> out;
    if (max_splits <= 0 || tokens.empty()) return out;

    std::string compact;
    std::vector<size_t> cuts;
    if (!parse_raw_pinyin_input(raw_input, compact, cuts)) return out;

    size_t count1 = 0, count2 = 0, fixed_len = 0;
    for (const auto & t : tokens) {
        if (t == "{1}") count1++;
        else if (t == "{2}") count2++;
        else fixed_len += t.size();
    }
    if (count1 == 0 || count2 == 0 || compact.size() <= fixed_len) return out;

    for (size_t len_a = 1; len_a <= 6; ++len_a) {
        const size_t used_a = count1 * len_a + fixed_len;
        if (used_a >= compact.size()) break;
        const size_t rem = compact.size() - used_a;
        if (rem % count2 != 0) continue;
        const size_t len_b = rem / count2;
        if (len_b < 1 || len_b > 6) continue;

        size_t pos = 0;
        std::string_view a_sv, b_sv;
        bool has_a = false, has_b = false, ok = true;
        std::vector<size_t> bounds;
        bounds.reserve(tokens.size());
        for (const auto & tok : tokens) {
            if (tok == "{1}") {
                std::string_view seg(compact.data() + pos, len_a);
                if (!has_a) { a_sv = seg; has_a = true; }
                else if (a_sv != seg) { ok = false; break; }
                pos += len_a;
            } else if (tok == "{2}") {
                std::string_view seg(compact.data() + pos, len_b);
                if (!has_b) { b_sv = seg; has_b = true; }
                else if (b_sv != seg) { ok = false; break; }
                pos += len_b;
            } else {
                if (std::string_view(compact.data() + pos, tok.size()) != tok) { ok = false; break; }
                pos += tok.size();
            }
            if (pos < compact.size()) bounds.push_back(pos);
        }
        if (!ok || pos != compact.size()) continue;
        if (!is_valid_pinyin_syllable(a_sv) || !is_valid_pinyin_syllable(b_sv)) continue;

        bool cuts_ok = true;
        for (size_t cut : cuts) {
            if (!std::binary_search(bounds.begin(), bounds.end(), cut)) {
                cuts_ok = false;
                break;
            }
        }
        if (!cuts_ok) continue;

        out.push_back({std::string(a_sv), std::string(b_sv)});
        if (static_cast<int>(out.size()) >= max_splits) break;
    }
    return out;
}

// 计算请求的确定性标识（供去重与缓存校验）
std::string make_async_key(uint64_t rules_ver, const std::string & raw_input, const std::string & ctx,
                           const std::vector<std::string> & sources) {
    std::string key = std::to_string(rules_ver) + "|" + raw_input + "|" + ctx + "|";
    for (size_t i = 0; i < sources.size(); ++i) {
        if (i > 0) key.push_back(',');
        key += sources[i];
    }
    return key;
}

}  // namespace

bool is_valid_pinyin_syllable(std::string_view syl) {
    if (syl.empty() || syl.size() > 6) return false;
    return valid_syllables().count(syl) > 0;
}

bool match_explicit_boundaries(std::string_view raw_input, const std::vector<std::string> & syllables) {
    std::string compact;
    std::vector<size_t> cuts;
    if (!parse_raw_pinyin_input(raw_input, compact, cuts)) return false;
    std::vector<size_t> valid_bounds;
    size_t pos = 0;
    for (const auto & s : syllables) {
        pos += s.size();
        if (pos < compact.size()) valid_bounds.push_back(pos);
    }
    if (pos != compact.size()) return false;
    // 每个显式隔音位置都必须落在音节边界上
    for (size_t cut : cuts) {
        if (!std::binary_search(valid_bounds.begin(), valid_bounds.end(), cut)) return false;
    }
    return true;
}

std::vector<InverseSplit> enumerate_inverse_splits(std::string_view raw_input, FormulaInverseKind kind, int max_splits) {
    std::vector<InverseSplit> out;
    if (max_splits <= 0 || kind == FormulaInverseKind::None) return out;

    std::string compact;
    std::vector<size_t> cuts;
    if (!parse_raw_pinyin_input(raw_input, compact, cuts)) return out;

    const std::string_view mid = (kind == FormulaInverseKind::AAYouBB) ? std::string_view("you") : std::string_view("");
    // 最小长度：A>=1, B>=1 => 2*1 + mid + 2*1
    if (compact.size() < 4 + mid.size()) return out;

    // 按 A 的长度升序枚举（切分位置升序）
    for (size_t len_a = 1; len_a <= 6; ++len_a) {
        if (2 * len_a + mid.size() + 2 > compact.size()) break;
        const size_t rest = compact.size() - 2 * len_a - mid.size();
        if (rest % 2 != 0) continue;
        const size_t len_b = rest / 2;
        if (len_b < 1 || len_b > 6) continue;

        std::string_view a1(compact.data(), len_a);
        std::string_view a2(compact.data() + len_a, len_a);
        if (a1 != a2) continue;
        if (!mid.empty() && std::string_view(compact.data() + 2 * len_a, mid.size()) != mid) continue;
        const size_t b_off = 2 * len_a + mid.size();
        std::string_view b1(compact.data() + b_off, len_b);
        std::string_view b2(compact.data() + b_off + len_b, len_b);
        if (b1 != b2) continue;

        if (!is_valid_pinyin_syllable(a1) || !is_valid_pinyin_syllable(b1)) continue;

        // 核验用户显式隔音边界不能切破 A、you、B 的内部
        std::vector<size_t> bounds;
        bounds.push_back(len_a);
        bounds.push_back(2 * len_a);
        if (!mid.empty()) bounds.push_back(2 * len_a + mid.size());
        bounds.push_back(b_off + len_b);
        bool cuts_ok = true;
        for (size_t cut : cuts) {
            if (!std::binary_search(bounds.begin(), bounds.end(), cut)) {
                cuts_ok = false;
                break;
            }
        }
        if (!cuts_ok) continue;

        out.push_back({std::string(a1), std::string(b1)});
        if (static_cast<int>(out.size()) >= max_splits) break;
    }
    return out;
}

bool is_natural_reduplication(std::string_view text) {
    std::vector<uint32_t> cps;
    if (!utf8_decode(text, cps)) return false;
    if (cps.size() == 4) {
        for (uint32_t cp : cps) {
            if (!is_han_cp(cp)) return false;
        }
        return cps[0] == cps[1] && cps[2] == cps[3];
    }
    if (cps.size() == 5) {
        for (uint32_t cp : cps) {
            if (!is_han_cp(cp)) return false;
        }
        // U+53C8 = '又'
        return cps[0] == cps[1] && cps[2] == 0x53C8 && cps[3] == cps[4];
    }
    return false;
}

FormulaInsertDecision decide_formula_position(const std::vector<FormulaNormalCandView> & normal_list,
                                              std::string_view formula_surface,
                                              size_t input_len) {
    // 1. 无正常菜单或无有效输出
    if (normal_list.empty() || formula_surface.empty() || input_len == 0) {
        return {false, 0, "no_menu_or_empty"};
    }

    // 2. 已有同文且同覆盖的完整候选：沿用已有条目和学习语义，不重复插入
    for (const auto & c : normal_list) {
        if (c.text == formula_surface && c.start == 0 && c.end == input_len) {
            return {false, 0, "duplicate"};
        }
    }

    // 3. 用户置顶或受保护的候选映射前缀：不拆开前缀，公式排在前缀之后
    size_t prefix_end = 0;
    while (prefix_end < normal_list.size() &&
           (normal_list[prefix_end].pinned || normal_list[prefix_end].protected_mapping)) {
        ++prefix_end;
    }
    if (prefix_end > 0) {
        return {true, prefix_end, "after_protected_prefix"};
    }

    // 以下考察正常首选（normal_list[0]）
    const auto & top = normal_list[0];

    // 4. 原首选文字本身为 XXYY 或 XX又YY（含散拼）：保留原首选，新词最靠前为第 2 位
    if (is_natural_reduplication(top.text)) {
        return {true, 1, "natural_redup_protected"};
    }

    // 5. 原首选为覆盖全码的词库整词、用户整词，或来源不明（非明确散拼）：保留原首选，公式排第 2 位
    const bool full_cover = (top.start == 0 && top.end == input_len);
    if (full_cover && top.confirmed_whole_word) {
        return {true, 1, "whole_word_protected"};
    }

    // 6. 仅当有明确证据表明原首选为散拼且无上述保护，才允许排第 1 位
    if (full_cover && top.confirmed_split && !top.confirmed_whole_word) {
        return {true, 0, "split_top"};
    }

    // 来源不明、部分候选、工具、未知派生或无法追溯生成项：保守处理，排第 2 位
    return {true, 1, "unknown_origin_protected"};
}

FormulaCompileResult compile_variants_yaml(std::string_view yaml_text, uint64_t version) {
    FormulaCompileResult res;
    auto snap = std::make_shared<FormulaSnapshot>();
    snap->version = version;

    auto add_err = [&](int line, std::string code, std::string msg) {
        res.errors.push_back({line, "error", std::move(code), std::move(msg)});
    };
    auto add_warn = [&](int line, std::string code, std::string msg) {
        res.warnings.push_back({line, "warning", std::move(code), std::move(msg)});
    };

    if (yaml_text.size() > kFormulaMaxFileBytes) {
        add_err(0, "file_too_large", "规则文件超过 1 MiB 上限");
        return res;
    }

    // 允许空文件或仅注释/空白的文件：视为合法空规则
    std::vector<uint32_t> tmp_cps;
    if (!utf8_decode(yaml_text, tmp_cps)) {
        add_err(0, "invalid_utf8", "规则文件包含非法 UTF-8 字节序列");
        return res;
    }
    if (has_forbidden_control_chars(yaml_text, /*allow_newlines=*/true)) {
        add_err(0, "control_char", "规则文件包含非法控制字符");
        return res;
    }

    // 按行拆开
    std::vector<std::string_view> lines;
    {
        size_t pos = 0;
        while (pos <= yaml_text.size()) {
            size_t nl = yaml_text.find('\n', pos);
            if (nl == std::string_view::npos) {
                lines.push_back(yaml_text.substr(pos));
                break;
            }
            lines.push_back(yaml_text.substr(pos, nl - pos));
            pos = nl + 1;
        }
    }

    enum class Section { Root, Sets, Rules };
    Section sec = Section::Root;
    bool has_version = false;
    int file_version = 0;
    std::string current_set_name;
    int current_set_indent = -1;
    std::unordered_map<std::string, std::vector<ParsedSetItem>> sets;
    std::vector<std::string> set_order;
    std::vector<ParsedRule> rules;

    auto set_rule_field = [&](ParsedRule & r, int line_no, std::string_view key, std::string_view val_raw) {
        std::string val, ec, em;
        if (!parse_yaml_scalar(val_raw, val, ec, em)) {
            add_err(line_no, ec, em);
            return;
        }
        if (key == "id") {
            r.id = std::move(val);
            r.has_id = true;
        } else if (key == "name") {
            r.name = std::move(val);
        } else if (key == "enabled") {
            if (val == "true" || val == "1") r.enabled = true;
            else if (val == "false" || val == "0") r.enabled = false;
            else add_err(line_no, "invalid_enabled", "enabled 仅支持 true 或 false");
        } else if (key == "inverse") {
            r.inverse = std::move(val);
            r.has_inverse = true;
        } else if (key == "source") {
            r.source = std::move(val);
            r.has_source = true;
        } else if (key == "form") {
            r.form = std::move(val);
            r.has_form = true;
        } else if (key == "spelling") {
            r.spelling = std::move(val);
            r.has_spelling = true;
        } else if (key == "context") {
            r.context = std::move(val);
            r.has_context = true;
        } else {
            add_err(line_no, "unknown_rule_key", "规则中存在未知字段：" + std::string(key));
        }
    };

    for (size_t idx = 0; idx < lines.size(); ++idx) {
        const int line_no = static_cast<int>(idx + 1);
        std::string_view raw = strip_yaml_comment(lines[idx]);
        std::string_view trimmed = trim_sv(raw);
        if (trimmed.empty()) continue;

        // 统计行首缩进（仅允许空格，拒绝 Tab 缩进引起歧义）
        size_t indent = 0;
        while (indent < raw.size() && raw[indent] == ' ') ++indent;
        if (indent < raw.size() && raw[indent] == '\t') {
            add_err(line_no, "yaml_tab_indent", "缩进请使用空格，不要使用 Tab");
            continue;
        }

        // 顶层键
        if (indent == 0) {
            current_set_name.clear();
            current_set_indent = -1;
            size_t colon = trimmed.find(':');
            if (colon == std::string_view::npos) {
                add_err(line_no, "yaml_syntax", "顶层行缺少冒号");
                continue;
            }
            std::string_view key = trim_sv(trimmed.substr(0, colon));
            std::string_view val = trim_sv(trimmed.substr(colon + 1));
            if (key == "version") {
                std::string s, ec, em;
                if (!parse_yaml_scalar(val, s, ec, em)) {
                    add_err(line_no, ec, em);
                    continue;
                }
                if (s != "1") {
                    add_err(line_no, "unknown_version", "不支持的规则版本（仅支持 version: 1）");
                    continue;
                }
                has_version = true;
                file_version = 1;
                sec = Section::Root;
            } else if (key == "sets") {
                if (!val.empty() && val != "{}") {
                    add_err(line_no, "yaml_syntax", "sets 下请换行缩进定义词集");
                }
                sec = Section::Sets;
            } else if (key == "rules") {
                if (!val.empty() && val != "[]") {
                    add_err(line_no, "yaml_syntax", "rules 下请换行缩进定义规则列表");
                }
                sec = Section::Rules;
            } else {
                add_err(line_no, "unknown_top_key", "未知顶层字段：" + std::string(key));
            }
            continue;
        }

        if (sec == Section::Sets) {
            // 块级列表项：- [词, 读音]
            if (!current_set_name.empty() && static_cast<int>(indent) > current_set_indent &&
                trimmed.size() >= 2 && trimmed[0] == '-' && (trimmed[1] == ' ' || trimmed[1] == '\t')) {
                std::string word, sp, ec, em;
                if (!parse_set_pair(trimmed.substr(1), word, sp, ec, em)) {
                    add_err(line_no, ec, em);
                    continue;
                }
                sets[current_set_name].push_back({std::move(word), std::move(sp), {}, {}, line_no});
                continue;
            }
            size_t colon = trimmed.find(':');
            if (colon == std::string_view::npos) {
                add_err(line_no, "yaml_syntax", "词集定义缺少冒号");
                continue;
            }
            std::string name, ec, em;
            if (!parse_yaml_scalar(trimmed.substr(0, colon), name, ec, em) || name.empty()) {
                add_err(line_no, ec.empty() ? "invalid_set_name" : ec,
                        em.empty() ? "词集名称不能为空" : em);
                continue;
            }
            if (sets.count(name)) {
                add_err(line_no, "duplicate_set", "词集名称重复：" + name);
                continue;
            }
            sets[name] = {};
            set_order.push_back(name);
            current_set_name = name;
            current_set_indent = static_cast<int>(indent);

            std::string_view val = trim_sv(trimmed.substr(colon + 1));
            if (val.empty() || val == "[]") continue;
            if (val.front() != '[' || val.back() != ']') {
                add_err(line_no, "yaml_set_format", "词集值必须为列表格式 [[汉字, 读音], ...]");
                continue;
            }
            std::vector<std::string_view> entries;
            if (!split_flow_items(val.substr(1, val.size() - 2), entries, ec, em)) {
                add_err(line_no, ec, em);
                continue;
            }
            for (auto item : entries) {
                std::string word, sp;
                if (!parse_set_pair(item, word, sp, ec, em)) {
                    add_err(line_no, ec, em);
                    continue;
                }
                sets[name].push_back({std::move(word), std::move(sp), {}, {}, line_no});
            }
            continue;
        }

        if (sec == Section::Rules) {
            if (trimmed[0] == '-' && (trimmed.size() == 1 || trimmed[1] == ' ' || trimmed[1] == '\t')) {
                ParsedRule r;
                r.line = line_no;
                std::string_view rest = trim_sv(trimmed.substr(1));
                if (!rest.empty()) {
                    size_t colon = rest.find(':');
                    if (colon == std::string_view::npos) {
                        add_err(line_no, "yaml_syntax", "规则项缺少冒号");
                        continue;
                    }
                    set_rule_field(r, line_no, trim_sv(rest.substr(0, colon)), rest.substr(colon + 1));
                }
                rules.push_back(std::move(r));
            } else {
                if (rules.empty()) {
                    add_err(line_no, "yaml_syntax", "规则字段前缺少列表项标记 -");
                    continue;
                }
                size_t colon = trimmed.find(':');
                if (colon == std::string_view::npos) {
                    add_err(line_no, "yaml_syntax", "规则字段缺少冒号");
                    continue;
                }
                set_rule_field(rules.back(), line_no, trim_sv(trimmed.substr(0, colon)), trimmed.substr(colon + 1));
            }
            continue;
        }

        add_err(line_no, "yaml_syntax", "缩进行未归属到 sets 或 rules");
    }

    // 空文件直接视为合法空快照
    if (!has_version && sets.empty() && rules.empty() && res.errors.empty()) {
        res.ok = true;
        res.snapshot = snap;
        return res;
    }
    if (!has_version || file_version != 1) {
        if (res.errors.empty()) {
            add_err(1, "missing_version", "缺少 version: 1");
        }
    }

    // 校验所有词集条目
    for (const auto & name : set_order) {
        auto & items = sets[name];
        std::unordered_map<std::string, int> word_seen;
        for (auto & item : items) {
            std::vector<uint32_t> cps;
            if (!is_all_han(item.word, &cps) || cps.empty() || cps.size() > 2) {
                add_err(item.line, "invalid_set_word",
                        "词集 " + name + " 中的「" + item.word + "」只支持 1 至 2 个汉字");
                continue;
            }
            item.chars = utf8_chars(item.word);
            item.syllables = split_ws(item.spelling_raw);
            if (item.syllables.size() != item.chars.size()) {
                add_err(item.line, "spelling_count_mismatch",
                        "词集 " + name + " 中「" + item.word + "」的音节数与汉字数不一致");
                continue;
            }
            bool bad_syl = false;
            for (const auto & s : item.syllables) {
                if (!is_valid_pinyin_syllable(s)) {
                    add_err(item.line, "invalid_syllable",
                            "词集 " + name + " 中「" + item.word + "」含非法拼音音节：" + s);
                    bad_syl = true;
                    break;
                }
            }
            if (bad_syl) continue;
            if (++word_seen[item.word] == 2) {
                add_warn(item.line, "polyphone_word",
                         "词集 " + name + " 中「" + item.word + "」配置了多个读音（多音词），请确认各读音无误");
            }
        }
    }

    // 校验并编译所有规则
    std::unordered_set<std::string> seen_rule_ids;
    std::unordered_map<std::string, std::string> explicit_first_owner;  // compact -> rule_id + surface
    int order_seq = 0;

    auto register_explicit = [&](FormulaCompiledEntry entry, int line_no) {
        if (snap->compiled_item_count >= kFormulaMaxCompiledItems) {
            add_err(line_no, "too_many_items", "编译后规则项总数超过 4096 上限");
            return;
        }
        if (entry.syllables.empty() || entry.syllables.size() > kFormulaMaxSyllables) {
            add_err(line_no, "too_many_syllables", "规则「" + entry.rule_id + "」音节数需在 1 至 16 之间");
            return;
        }
        const int cp_len = utf8_len(entry.surface);
        if (cp_len <= 0 || static_cast<size_t>(cp_len) > kFormulaMaxOutputCodepoints) {
            add_err(line_no, "output_length_invalid", "规则「" + entry.rule_id + "」输出长度需在 1 至 32 个字符之间");
            return;
        }
        for (const auto & s : entry.syllables) {
            if (!is_valid_pinyin_syllable(s)) {
                add_err(line_no, "invalid_syllable", "规则「" + entry.rule_id + "」含非法拼音音节：" + s);
                return;
            }
        }
        entry.compact_spelling = join_syllables(entry.syllables, "");
        entry.order = ++order_seq;

        FormulaPreviewItem pv;
        pv.rule_id = entry.rule_id;
        pv.kind = (entry.kind == FormulaRuleKind::Alias) ? "alias" : "set";
        pv.spelling = join_syllables(entry.syllables, " ");
        pv.compact_spelling = entry.compact_spelling;
        pv.surface = entry.surface;
        pv.semantic = entry.semantic;

        auto it = explicit_first_owner.find(entry.compact_spelling);
        if (it != explicit_first_owner.end()) {
            pv.has_conflict = true;
            pv.conflict_note = "与 " + it->second + " 重码，按优先级与顺序采用前者";
            add_warn(line_no, "spelling_conflict",
                     "读音 " + pv.spelling + " 与已有规则重码（" + it->second + "）");
        } else {
            explicit_first_owner[entry.compact_spelling] = entry.rule_id + "→" + entry.surface;
        }
        res.previews.push_back(std::move(pv));

        if (entry.kind == FormulaRuleKind::Alias) {
            snap->alias_index[entry.compact_spelling].push_back(std::move(entry));
        } else {
            snap->set_index[entry.compact_spelling].push_back(std::move(entry));
        }
        snap->compiled_item_count++;
    };

    for (const auto & r : rules) {
        if (!r.has_id || r.id.empty()) {
            add_err(r.line, "missing_rule_id", "规则缺少 id");
            continue;
        }
        if (!seen_rule_ids.insert(r.id).second) {
            add_err(r.line, "duplicate_rule_id", "规则 id 重复：" + r.id);
            continue;
        }

        FormulaContextMode ctx_mode = FormulaContextMode::Surface;
        if (r.has_context && !r.context.empty()) {
            if (r.context == "surface") {
                ctx_mode = FormulaContextMode::Surface;
            } else if (r.context == "source") {
                ctx_mode = FormulaContextMode::Source;
            } else {
                add_err(r.line, "invalid_context", "规则「" + r.id + "」的 context 仅支持 surface 或 source");
                continue;
            }
        }

        if (r.has_inverse) {
            if (r.has_source) {
                add_err(r.line, "invalid_inverse_rule", "可逆模板规则不能同时指定 source");
                continue;
            }
            FormulaInverseKind ik = FormulaInverseKind::None;
            std::vector<std::string> sp_tokens;
            if (r.inverse == "AA又BB") {
                if (r.has_form || r.has_spelling) {
                    add_err(r.line, "invalid_inverse_rule", "内建可逆模板 AA又BB 不能同时指定 form 或 spelling");
                    continue;
                }
                ik = FormulaInverseKind::AAYouBB;
            } else if (r.inverse == "AABB") {
                if (r.has_form || r.has_spelling) {
                    add_err(r.line, "invalid_inverse_rule", "内建可逆模板 AABB 不能同时指定 form 或 spelling");
                    continue;
                }
                ik = FormulaInverseKind::AABB;
            } else if (r.inverse == "custom") {
                if (!r.has_form || r.form.empty() || !r.has_spelling || r.spelling.empty()) {
                    add_err(r.line, "missing_form_or_spelling", "自定义二字词重组规则必须提供 form 和 spelling");
                    continue;
                }
                // 试展开校验占位符与输出长度
                std::string sample_out, ec, em;
                if (!expand_template(r.form, {"甲", "乙"}, /*allow_placeholders=*/true, sample_out, ec, em)) {
                    add_err(r.line, ec, "规则「" + r.id + "」form：" + em);
                    continue;
                }
                const int cp_len = utf8_len(sample_out);
                if (cp_len <= 0 || static_cast<size_t>(cp_len) > kFormulaMaxOutputCodepoints) {
                    add_err(r.line, "output_length_invalid", "规则「" + r.id + "」输出长度需在 1 至 32 个字符之间");
                    continue;
                }
                sp_tokens = split_ws(r.spelling);
                if (sp_tokens.empty() || sp_tokens.size() > kFormulaMaxSyllables) {
                    add_err(r.line, "too_many_syllables", "规则「" + r.id + "」音节数需在 1 至 16 之间");
                    continue;
                }
                bool has1 = false, has2 = false, bad_tok = false;
                for (const auto & t : sp_tokens) {
                    if (t == "{1}") has1 = true;
                    else if (t == "{2}") has2 = true;
                    else if (!is_valid_pinyin_syllable(t)) {
                        add_err(r.line, "invalid_syllable", "规则「" + r.id + "」含非法拼音音节：" + t);
                        bad_tok = true;
                        break;
                    }
                }
                if (bad_tok) continue;
                if (!has1 || !has2) {
                    add_err(r.line, "inverse_missing_vars", "自定义二字词重组规则的读音必须同时包含 {1} 和 {2}");
                    continue;
                }
                ik = FormulaInverseKind::Custom;
            } else {
                add_err(r.line, "unknown_inverse", "不支持的可逆模板（支持 AA又BB、AABB、custom）：" + r.inverse);
                continue;
            }
            if (r.enabled) {
                snap->inverse_rules.push_back({r.id, ik, ctx_mode, r.form, sp_tokens, ++order_seq});
            }
            FormulaPreviewItem pv;
            pv.rule_id = r.id;
            pv.kind = "inverse";
            pv.spelling = (ik == FormulaInverseKind::AAYouBB) ? "A A you B B"
                          : (ik == FormulaInverseKind::AABB)  ? "A A B B"
                                                              : r.spelling;
            pv.surface = (ik == FormulaInverseKind::Custom) ? r.form : r.inverse;
            pv.semantic = (ctx_mode == FormulaContextMode::Source) ? "反查得到的二字原词" : "";
            res.previews.push_back(std::move(pv));
            continue;
        }

        if (r.has_source) {
            auto sit = sets.find(r.source);
            if (sit == sets.end()) {
                add_err(r.line, "unknown_source_set", "规则「" + r.id + "」引用了不存在的词集：" + r.source);
                continue;
            }
            if (!r.has_form || r.form.empty() || !r.has_spelling || r.spelling.empty()) {
                add_err(r.line, "missing_form_or_spelling", "词集规则「" + r.id + "」必须提供 form 和 spelling");
                continue;
            }
            for (const auto & item : sit->second) {
                if (item.chars.empty() || item.syllables.empty()) continue;  // 前面已报错
                std::string surface, sp_expanded, ec, em;
                if (!expand_template(r.form, item.chars, /*allow_placeholders=*/true, surface, ec, em)) {
                    add_err(r.line, ec, "规则「" + r.id + "」form：" + em);
                    break;
                }
                if (!expand_template(r.spelling, item.syllables, /*allow_placeholders=*/true, sp_expanded, ec, em)) {
                    add_err(r.line, ec, "规则「" + r.id + "」spelling：" + em);
                    break;
                }
                if (!r.enabled) continue;
                FormulaCompiledEntry e;
                e.rule_id = r.id;
                e.kind = FormulaRuleKind::SetTemplate;
                e.syllables = split_ws(sp_expanded);
                e.surface = std::move(surface);
                e.source_word = item.word;
                if (ctx_mode == FormulaContextMode::Source && item.word != e.surface) {
                    e.semantic = item.word;
                }
                register_explicit(std::move(e), r.line);
            }
            continue;
        }

        // 指定读音 / 显式别名
        if (!r.has_form || r.form.empty() || !r.has_spelling || r.spelling.empty()) {
            add_err(r.line, "missing_form_or_spelling", "规则「" + r.id + "」必须提供 form 和 spelling（或 inverse）");
            continue;
        }
        if (ctx_mode == FormulaContextMode::Source) {
            add_err(r.line, "context_source_without_source", "无词集来源的规则不能将 context 设为 source");
            continue;
        }
        std::string surface, sp_expanded, ec, em;
        if (!expand_template(r.form, {}, /*allow_placeholders=*/false, surface, ec, em)) {
            add_err(r.line, ec, "规则「" + r.id + "」form：" + em);
            continue;
        }
        if (!expand_template(r.spelling, {}, /*allow_placeholders=*/false, sp_expanded, ec, em)) {
            add_err(r.line, ec, "规则「" + r.id + "」spelling：" + em);
            continue;
        }
        if (!r.enabled) continue;
        FormulaCompiledEntry e;
        e.rule_id = r.id;
        e.kind = FormulaRuleKind::Alias;
        e.syllables = split_ws(sp_expanded);
        e.surface = std::move(surface);
        register_explicit(std::move(e), r.line);
    }

    if (res.errors.empty()) {
        res.ok = true;
        res.snapshot = snap;
    }
    return res;
}

std::string formula_validate_json(std::string_view yaml_text) {
    FormulaCompileResult r = compile_variants_yaml(yaml_text, 1);
    JValue root = JValue::object();
    root.set("ok", JValue::boolean(r.ok));

    JValue errs = JValue::array();
    for (const auto & d : r.errors) {
        JValue o = JValue::object();
        o.set("line", JValue::integer(d.line));
        o.set("code", JValue::str(d.code));
        o.set("message", JValue::str(d.message));
        errs.push(std::move(o));
    }
    root.set("errors", std::move(errs));

    JValue warns = JValue::array();
    for (const auto & d : r.warnings) {
        JValue o = JValue::object();
        o.set("line", JValue::integer(d.line));
        o.set("code", JValue::str(d.code));
        o.set("message", JValue::str(d.message));
        warns.push(std::move(o));
    }
    root.set("warnings", std::move(warns));

    JValue pvs = JValue::array();
    for (const auto & p : r.previews) {
        JValue o = JValue::object();
        o.set("rule_id", JValue::str(p.rule_id));
        o.set("kind", JValue::str(p.kind));
        o.set("spelling", JValue::str(p.spelling));
        o.set("compact_spelling", JValue::str(p.compact_spelling));
        o.set("surface", JValue::str(p.surface));
        o.set("semantic", JValue::str(p.semantic));
        o.set("has_conflict", JValue::boolean(p.has_conflict));
        o.set("conflict_note", JValue::str(p.conflict_note));
        pvs.push(std::move(o));
    }
    root.set("previews", std::move(pvs));

    JValue stats = JValue::object();
    stats.set("compiled_items", JValue::integer(static_cast<int64_t>(r.snapshot ? r.snapshot->compiled_item_count : 0)));
    stats.set("inverse_rules", JValue::integer(static_cast<int64_t>(r.snapshot ? r.snapshot->inverse_rules.size() : 0)));
    root.set("stats", std::move(stats));
    return root.encode();
}

FormulaStore::FormulaStore() : snap_(std::make_shared<FormulaSnapshot>()) {}

std::shared_ptr<const FormulaSnapshot> FormulaStore::current() const {
    std::lock_guard<std::mutex> lk(mu_);
    return snap_;
}

void FormulaStore::clear() {
    std::lock_guard<std::mutex> lk(mu_);
    snap_ = std::make_shared<FormulaSnapshot>();
    has_file_ = false;
    last_mtime_ = 0;
    last_size_ = 0;
}

FormulaCompileResult FormulaStore::load_from_string_for_test(std::string_view yaml_text) {
    std::lock_guard<std::mutex> lk(mu_);
    FormulaCompileResult r = compile_variants_yaml(yaml_text, next_version_);
    if (r.ok && r.snapshot) {
        snap_ = r.snapshot;
        next_version_++;
    }
    return r;
}

void FormulaStore::refresh(const std::string & user_dir, bool force) {
    if (user_dir.empty()) return;
    const int64_t now = now_sec();
    std::string path;
    {
        std::lock_guard<std::mutex> lk(mu_);
        path = (std::filesystem::path(user_dir) / kFormulaFileName).string();
        if (!force && path == last_path_ && now - last_check_sec_ < 2) return;
        last_check_sec_ = now;
    }

    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    if (ec) return;
    if (!exists) {
        std::lock_guard<std::mutex> lk(mu_);
        if (has_file_ || path != last_path_) {
            snap_ = std::make_shared<FormulaSnapshot>();
            has_file_ = false;
            last_path_ = path;
            last_mtime_ = 0;
            last_size_ = 0;
        }
        return;
    }

    const auto fsize = std::filesystem::file_size(path, ec);
    if (ec) return;
    const auto ftime = std::filesystem::last_write_time(path, ec);
    if (ec) return;
    const int64_t mtime = std::chrono::duration_cast<std::chrono::nanoseconds>(ftime.time_since_epoch()).count();

    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!force && has_file_ && path == last_path_ && mtime == last_mtime_ && fsize == last_size_) {
            return;
        }
    }

    if (fsize > kFormulaMaxFileBytes) {
        // 超过上限：校验失败，保留上一个有效快照
        std::lock_guard<std::mutex> lk(mu_);
        has_file_ = true;
        last_path_ = path;
        last_mtime_ = mtime;
        last_size_ = fsize;
        return;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in) return;
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    uint64_t ver = 0;
    {
        std::lock_guard<std::mutex> lk(mu_);
        ver = next_version_;
    }
    FormulaCompileResult r = compile_variants_yaml(content, ver);
    std::lock_guard<std::mutex> lk(mu_);
    has_file_ = true;
    last_path_ = path;
    last_mtime_ = mtime;
    last_size_ = fsize;
    if (r.ok && r.snapshot) {
        snap_ = r.snapshot;
        next_version_++;
    }
    // 校验失败时保留上一个有效 snap_（首次失败则保持初始空快照）
}

FormulaMatchResult evaluate_formula(const FormulaSnapshot & snap,
                                    const FormulaEvalInput & in,
                                    SessionHost & host,
                                    AiBackend * ai) {
    FormulaMatchResult res;
    if (snap.empty() || in.raw_input.empty()) return res;

    // 受限输入不启用公式请求和语义映射（§1）
    if (in.restricted) return res;

    std::string compact;
    std::vector<size_t> cuts;
    if (!parse_raw_pinyin_input(in.raw_input, compact, cuts)) return res;

    // 1. 优先级 1：指定读音（显式别名），直接查表，不发打分请求
    if (auto it = snap.alias_index.find(compact); it != snap.alias_index.end()) {
        for (const auto & e : it->second) {
            if (match_explicit_boundaries(in.raw_input, e.syllables)) {
                res.matched = true;
                res.kind = FormulaRuleKind::Alias;
                res.rule_id = e.rule_id;
                res.surface = e.surface;
                res.semantic = e.semantic;
                res.chosen_source = e.source_word;
                return res;
            }
        }
    }

    // 2. 优先级 2：词集套用，直接查表，不发打分请求
    if (auto it = snap.set_index.find(compact); it != snap.set_index.end()) {
        for (const auto & e : it->second) {
            if (match_explicit_boundaries(in.raw_input, e.syllables)) {
                res.matched = true;
                res.kind = FormulaRuleKind::SetTemplate;
                res.rule_id = e.rule_id;
                res.surface = e.surface;
                res.semantic = e.semantic;
                res.chosen_source = e.source_word;
                return res;
            }
        }
    }

    // 3. 优先级 3：可逆模板（按文件顺序，命中第一条有效规则即止）
    for (const auto & rule : snap.inverse_rules) {
        auto splits = (rule.kind == FormulaInverseKind::Custom)
                          ? enumerate_custom_inverse_splits(in.raw_input, rule.spelling_tokens, kFormulaMaxInverseSplits)
                          : enumerate_inverse_splits(in.raw_input, rule.kind, kFormulaMaxInverseSplits);
        if (splits.empty()) continue;

        struct CandidateSource {
            std::string text;
            std::optional<double> weight;
            size_t enum_order = 0;
        };
        std::vector<CandidateSource> merged;
        std::unordered_map<std::string, size_t> seen_idx;
        size_t seq = 0;

        for (const auto & sp : splits) {
            auto entries = host.lookup_exact_phrase(sp.a, sp.b, kFormulaMaxInverseEntriesPerSplit);
            for (const auto & de : entries) {
                // 仅保留已核验真实读音的精确二字汉字词
                if (!de.reading_verified) continue;
                std::vector<uint32_t> cps;
                if (!is_all_han(de.text, &cps) || cps.size() != 2) continue;

                auto sit = seen_idx.find(de.text);
                if (sit == seen_idx.end()) {
                    seen_idx[de.text] = merged.size();
                    merged.push_back({de.text, de.weight, seq++});
                } else {
                    // 合并同文，保留更优的可比权重
                    auto & existing = merged[sit->second];
                    if (de.weight && (!existing.weight || *de.weight > *existing.weight)) {
                        existing.weight = de.weight;
                    }
                }
            }
        }

        if (merged.empty()) continue;

        // 确定性回退排序：有可比词典权重降序，缺值排后，同权重按词典枚举序、码点序打破平局
        bool any_missing_weight = false;
        for (const auto & c : merged) {
            if (!c.weight.has_value()) any_missing_weight = true;
        }
        std::sort(merged.begin(), merged.end(), [](const CandidateSource & a, const CandidateSource & b) {
            if (a.weight.has_value() != b.weight.has_value()) return a.weight.has_value();
            if (a.weight.has_value() && *a.weight != *b.weight) return *a.weight > *b.weight;
            if (a.enum_order != b.enum_order) return a.enum_order < b.enum_order;
            return a.text < b.text;
        });

        std::string winner = merged[0].text;
        res.weight_missing = any_missing_weight;

        // 单解直接套模板（0 模型请求）
        if (merged.size() > 1) {
            res.disambig_sources.reserve(merged.size());
            for (const auto & c : merged) res.disambig_sources.push_back(c.text);
            res.async_key = in.scope + "|" + make_async_key(snap.version, in.raw_input, in.model_context, res.disambig_sources);

            bool disambiguated_by_model = false;
            if (ai && in.ai_enabled && !in.model_context.empty() && ai->is_ready()) {
                const bool submit = in.allow_submit_async && (!in.submitted || in.submitted->insert(res.async_key).second);
                AsyncScoreOutcome ao = ai->score_async(in.model_context, res.disambig_sources, res.async_key, submit);
                if (ao.state == AsyncScoreOutcome::State::Ready) {
                    // 只在组内比较有限分数；分数相同沿用确定性回退顺序（即 merged 顺序）
                    double best_score = -std::numeric_limits<double>::infinity();
                    bool has_valid = false;
                    size_t best_idx = 0;
                    for (size_t i = 0; i < merged.size(); ++i) {
                        auto it = ao.scores.find(merged[i].text);
                        if (it == ao.scores.end()) continue;
                        const double sc = it->second;
                        if (!std::isfinite(sc) || sc <= -1e8) continue;  // 忽略非有限分或 OOV 无效分
                        if (!has_valid || sc > best_score) {
                            best_score = sc;
                            best_idx = i;
                            has_valid = true;
                        }
                    }
                    if (has_valid) {
                        winner = merged[best_idx].text;
                        disambiguated_by_model = true;
                    }
                } else if (ao.state == AsyncScoreOutcome::State::Pending) {
                    res.pending_async = true;
                }
            }
            res.used_model = disambiguated_by_model;
            res.used_fallback = !disambiguated_by_model;
        }

        std::string surface = apply_inverse_surface(rule, winner);
        if (surface.empty()) continue;

        res.matched = true;
        res.kind = FormulaRuleKind::Inverse;
        res.rule_id = rule.rule_id;
        res.surface = std::move(surface);
        res.chosen_source = winner;
        res.span_start = 0;
        res.span_end = in.raw_input.size();
        if (rule.context == FormulaContextMode::Source && winner != res.surface) {
            res.semantic = winner;
        }
        return res;
    }

    return res;
}

namespace {

// 合法拼音前缀集合（用于识别末尾未完成音节，如 "zh"、"chu" 等，确保续打不吞键）
const std::unordered_set<std::string_view> & valid_syllable_prefixes() {
    static const std::unordered_set<std::string_view> kPrefixes = [] {
        std::unordered_set<std::string_view> ps;
        for (std::string_view syl : valid_syllables()) {
            for (size_t len = 1; len <= syl.size(); ++len) {
                ps.insert(syl.substr(0, len));
            }
        }
        return ps;
    }();
    return kPrefixes;
}

// 去除首尾分隔符后返回原始字节子串 [raw_s, raw_e)
std::string trim_seps(std::string_view s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == '\'' || s[b] == ' ')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == '\'' || s[e - 1] == ' ')) --e;
    return std::string(s.substr(b, e - b));
}

// 快速判断某段 span_raw 在结构上是否可能命中快照中的任意规则（不查词典，O(1) 级过滤）
bool span_matches_structure(const FormulaSnapshot & snap, std::string_view span_raw,
                            std::string_view span_compact) {
    if (auto it = snap.alias_index.find(std::string(span_compact)); it != snap.alias_index.end()) {
        for (const auto & e : it->second) {
            if (match_explicit_boundaries(span_raw, e.syllables)) return true;
        }
    }
    if (auto it = snap.set_index.find(std::string(span_compact)); it != snap.set_index.end()) {
        for (const auto & e : it->second) {
            if (match_explicit_boundaries(span_raw, e.syllables)) return true;
        }
    }
    for (const auto & rule : snap.inverse_rules) {
        auto splits = (rule.kind == FormulaInverseKind::Custom)
                          ? enumerate_custom_inverse_splits(span_raw, rule.spelling_tokens, 1)
                          : enumerate_inverse_splits(span_raw, rule.kind, 1);
        if (!splits.empty()) return true;
    }
    return false;
}

}  // namespace

std::vector<FormulaSpanCandidate> find_valid_formula_spans(const FormulaSnapshot & snap,
                                                           std::string_view raw_input,
                                                           const FormulaSpanHint & prev_hint) {
    std::vector<FormulaSpanCandidate> out;
    if (snap.empty() || raw_input.empty() || raw_input.size() > 80) return out;

    // 1. 提取紧缩小写拼音、每个字母的原始字节位置，以及显式隔音符硬边界
    std::string compact;
    std::vector<size_t> orig_idx;  // compact[i] 在 raw_input 中的字节下标
    std::vector<bool> cut_before;  // cut_before[i] 表示 compact[i] 前紧邻显式分隔符
    bool prev_sep = true;
    for (size_t i = 0; i < raw_input.size(); ++i) {
        char c = raw_input[i];
        if (c >= 'a' && c <= 'z') {
            cut_before.push_back(!compact.empty() && prev_sep);
            compact.push_back(c);
            orig_idx.push_back(i);
            prev_sep = false;
        } else if (c == '\'' || c == ' ') {
            if (prev_sep) return out;  // 开头或连续分隔符视为非法
            prev_sep = true;
        } else {
            return out;
        }
    }
    if (prev_sep || compact.empty()) return out;

    const size_t n = compact.size();
    auto crosses_cut = [&](size_t l, size_t r) -> bool {
        for (size_t k = l + 1; k < r; ++k) {
            if (cut_before[k]) return true;
        }
        return false;
    };

    // 2. 前缀全拼合法切分 DP：pref_ok[i] 表示 compact[0..i) 可由合法完整音节构成
    std::vector<bool> pref_ok(n + 1, false);
    pref_ok[0] = true;
    for (size_t i = 0; i < n; ++i) {
        if (!pref_ok[i]) continue;
        for (size_t len = 1; len <= 6 && i + len <= n; ++len) {
            if (crosses_cut(i, i + len)) break;
            if (is_valid_pinyin_syllable(std::string_view(compact.data() + i, len))) {
                pref_ok[i + len] = true;
            }
        }
    }

    // 3. 后缀全拼合法切分 DP（允许末尾暂留未完成合法音节前缀，不吞键）
    std::vector<bool> suf_ok(n + 1, false);
    suf_ok[n] = true;
    const auto & prefixes = valid_syllable_prefixes();
    for (size_t len = 1; len <= 6 && len <= n; ++len) {
        const size_t pos = n - len;
        if (!crosses_cut(pos, n) && prefixes.count(std::string_view(compact.data() + pos, len)) > 0) {
            suf_ok[pos] = true;
        }
    }
    for (size_t i = n; i-- > 0;) {
        if (suf_ok[i]) continue;
        for (size_t len = 1; len <= 6 && i + len <= n; ++len) {
            if (crosses_cut(i, i + len)) break;
            if (suf_ok[i + len] && is_valid_pinyin_syllable(std::string_view(compact.data() + i, len))) {
                suf_ok[i] = true;
                break;
            }
        }
    }

    // 4. 在合法音节边界 (s, e) 上查找结构命中的公式片段
    for (size_t s = 0; s < n; ++s) {
        if (!pref_ok[s]) continue;
        for (size_t e = n; e > s; --e) {
            if (!suf_ok[e]) continue;
            // 片段长度至少 2 字节（单字母不能构成常见模板；显式别名单音节至少 1 字节也允许）
            const size_t raw_s = orig_idx[s];
            const size_t raw_e = orig_idx[e - 1] + 1;
            std::string_view span_raw = raw_input.substr(raw_s, raw_e - raw_s);
            std::string_view span_compact(compact.data() + s, e - s);
            if (!span_matches_structure(snap, span_raw, span_compact)) continue;

            FormulaSpanCandidate cand;
            cand.start = raw_s;
            cand.end = raw_e;
            cand.prefix_raw = trim_seps(raw_input.substr(0, raw_s));
            cand.span_raw = std::string(span_raw);
            cand.suffix_raw = trim_seps(raw_input.substr(raw_e));
            out.push_back(std::move(cand));
            if (out.size() >= 12) break;
        }
        if (out.size() >= 12) break;
    }

    // 5. 按 v0.3 §3.1 排序：优先沿用仍有效的旧区间；否则起点最早、同起点覆盖最长
    std::stable_sort(out.begin(), out.end(), [&](const FormulaSpanCandidate & a, const FormulaSpanCandidate & b) {
        const bool a_prev = prev_hint.valid && a.start == prev_hint.start && a.end == prev_hint.end;
        const bool b_prev = prev_hint.valid && b.start == prev_hint.start && b.end == prev_hint.end;
        if (a_prev != b_prev) return a_prev;
        if (a.start != b.start) return a.start < b.start;
        return (a.end - a.start) > (b.end - b.start);
    });
    return out;
}

FormulaMatchResult evaluate_formula_in_sentence(const FormulaSnapshot & snap,
                                                const FormulaEvalInput & in,
                                                const FormulaSpanHint & prev_hint,
                                                SessionHost & host,
                                                AiBackend * ai,
                                                const std::function<std::string(const std::string &)> & prefix_text_fn) {
    FormulaMatchResult empty_res;
    if (snap.empty() || in.raw_input.empty() || in.restricted) return empty_res;

    auto spans = find_valid_formula_spans(snap, in.raw_input, prev_hint);
    if (spans.empty()) return empty_res;

    constexpr size_t kMaxSpanTries = 6;
    for (size_t i = 0; i < spans.size() && i < kMaxSpanTries; ++i) {
        const auto & sp = spans[i];
        FormulaEvalInput sub_in = in;
        sub_in.raw_input = sp.span_raw;
        sub_in.scope += "|" + std::to_string(sp.start) + ":" + std::to_string(sp.end) + "|" + sp.prefix_raw;
        if (!sp.prefix_raw.empty() && prefix_text_fn) {
            std::string ptxt = prefix_text_fn(sp.prefix_raw);
            if (!ptxt.empty()) sub_in.model_context += ptxt;
        }
        FormulaMatchResult m = evaluate_formula(snap, sub_in, host, ai);
        if (m.matched) {
            m.span_start = sp.start;
            m.span_end = sp.end;
            m.prefix_raw = sp.prefix_raw;
            m.suffix_raw = sp.suffix_raw;
            return m;
        }
    }
    return empty_res;
}

}  // namespace suzu::logic
