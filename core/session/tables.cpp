#include "session/tables.h"

#include <algorithm>
#include <utility>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <tuple>
#include <unordered_set>

namespace suzu::session {

namespace fs = std::filesystem;
using input::Candidate;
using input::Extra;
using input::TextTable;
using Table = std::shared_ptr<const TextTable>;
using Spellings = std::vector<std::vector<std::string>>;   // 音节编号 → 按键

namespace {

constexpr size_t kMaxVariants = 256;        // 一个词最多几种打法
constexpr size_t kCompletions = 50;         // 没打完时最多补全几个词
constexpr size_t kPartsShown = 200;

bool is_upper(char c) { return c >= 'A' && c <= 'Z'; }
bool is_alnum(char c) { return (c >= 'a' && c <= 'z') || is_upper(c) || (c >= '0' && c <= '9'); }
std::string lower(std::string s) {
    for (char & c : s) if (is_upper(c)) c = static_cast<char>(c + 32);
    return s;
}
size_t utf8_size(char c) {
    const auto u = static_cast<unsigned char>(c);
    return u < 0x80 ? 1 : u >= 0xF0 ? 4 : u >= 0xE0 ? 3 : 2;
}

std::string find_file(const Tables::Sources & src, const std::string & name) {
    std::error_code ec;
    for (const std::string & dir : {src.user_dir, src.shared_dir}) {
        const fs::path p = fs::u8path(dir) / fs::u8path(name);
        if (dir.empty()) continue;
        if (src.seen) src.seen->push_back(config::stat_source(p.u8string()));
        if (fs::is_regular_file(p, ec)) return p.u8string();
    }
    return {};
}

std::string read_file(const std::string & path) {
    std::ifstream in(fs::u8path(path), std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// 逐行给出以制表符分隔的列。yaml：词条在 ... 之后
template <class F>
void each_row(const std::string & path, bool yaml, F && f) {
    std::ifstream in(fs::u8path(path), std::ios::binary);
    bool body = !yaml;
    std::vector<std::string_view> col;
    for (std::string l; std::getline(in, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (!body) { body = l.compare(0, 3, "...") == 0; continue; }
        if (l.empty() || l[0] == '#') continue;
        col.clear();
        for (size_t p = 0; p <= l.size();) {
            const size_t e = std::min(l.find('\t', p), l.size());
            col.push_back(std::string_view(l).substr(p, e - p));
            p = e + 1;
        }
        f(col);
    }
}
int32_t weight_of(const std::vector<std::string_view> & col, size_t i) { return i < col.size() ? std::atoi(std::string(col[i]).c_str()) : 0; }

// 一串按键片段，每段有几种打法：全部组合
std::vector<std::string> combine(const std::vector<std::vector<std::string>> & seq) {
    std::vector<std::string> out{""};
    for (const auto & options : seq) {
        std::vector<std::string> next;
        for (const auto & a : out) for (const auto & b : options) if (next.size() < kMaxVariants) next.push_back(a + b);
        out = std::move(next);
    }
    return out;
}

class Keys {   // 读音 → 当前方案的按键
public:
    Keys(const input::WordIndex & lex, Spellings s) : lex_(lex), spell_(std::move(s)) {}
    std::vector<std::string> of(const std::string & syllable) const {   // 词典里没有的音节照写
        const int id = lex_.syllable_id(syllable);
        return id >= 0 && static_cast<size_t>(id) < spell_.size() && !spell_[static_cast<size_t>(id)].empty()
                   ? spell_[static_cast<size_t>(id)] : std::vector<std::string>{syllable};
    }
    uint64_t stamp() const {
        uint64_t h = input::hash64("", 0);
        for (const auto & v : spell_) for (const auto & s : v) h = input::hash64(s.c_str(), s.size() + 1, h);
        return h;
    }
private:
    const input::WordIndex & lex_;
    Spellings spell_;
};

// 英文词里的数字与符号怎么读：依次替换，替换前后的写法都保留。zh 为汉语读法，按方案换算成按键
struct Spoken { const char * from; const char * to; bool zh; };
constexpr Spoken kSpoken[] = {
    {"11", "eleven", false}, {"12", "twelve", false}, {"13", "thirteen", false}, {"15", "fifteen", false}, {"18", "eighteen", false},
    {"14", "fourteen", false}, {"16", "sixteen", false}, {"17", "seventeen", false}, {"19", "nineteen", false},
    {"0", "o", false}, {"0", "zero", false}, {"10", "ten", false}, {"1", "one", false}, {"2", "to", false}, {"2", "two", false},
    {"3", "three", false}, {"4", "for", false}, {"4", "four", false}, {"5", "five", false}, {"6", "six", false}, {"7", "seven", false},
    {"8", "eight", false}, {"9", "nine", false}, {"+", "plus", false}, {".", "dot", false}, {"@", "at", false}, {"-", "hyphen", false},
    {"#", "hash", false}, {"#", "number", false}, {"#", "sharp", false}, {"&", "and", false}, {"%", "percent", false},
    {".", "dian", true}, {"+", "jia", true}, {"#", "jing", true},
    {"10", "shi", true}, {"0", "ling", true}, {"1", "yi", true}, {"2", "er", true}, {"2", "liang", true}, {"3", "san", true},
    {"4", "si", true}, {"5", "wu", true}, {"6", "liu", true}, {"7", "qi", true}, {"8", "ba", true}, {"9", "jiu", true},
};

std::string replace_all(std::string s, const std::string & from, const std::string & to) {
    for (size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, from.size(), to);
    return s;
}

// 两位数与整十整百的汉语读法：12 → shi2、40 → 4shi、25 → 2shi5、500 → 5bai
std::string count_words(const std::string & s, const Keys & keys) {
    std::string out;
    for (size_t p = 0; p < s.size();) {
        size_t e = p;
        while (e < s.size() && s[e] >= '0' && s[e] <= '9') e++;
        if (e == p) { out += s[p++]; continue; }
        const std::string n = s.substr(p, e - p);
        const size_t zeros = n.size() - 1 - n.find_last_not_of('0');
        static const char * kUnit[] = {"", "shi", "bai", "qian", "wan"};
        if (n[0] != '0' && n.size() <= 5 && zeros == n.size() - 1 && zeros) out += (n[0] == '1' && zeros == 1 ? "" : n.substr(0, 1)) + keys.of(kUnit[zeros])[0];
        else if (n.size() == 2 && n[0] != '0') out += (n[0] == '1' ? "" : n.substr(0, 1)) + keys.of("shi")[0] + n[1];
        else out += n;
        p = e;
    }
    return out;
}

// 编码折叠成小写，查的时候也折叠。不足四个字母的大写缩写按原样打才算，免得混进拼音
void fold(const std::string & code, std::vector<std::string> & out) {
    const auto add = [&](std::string s) { if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(std::move(s)); };
    if (code.size() >= 4 || std::none_of(code.begin(), code.end(), is_upper)) return add(lower(code));
    std::string all = code, first = code;
    for (char & c : all) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    first[0] = all[0];
    add(code);
    add(first);
    add(all);
}

std::vector<std::string> english_keys(const std::string & code, const Keys & keys) {
    std::vector<std::string> out;
    if (std::all_of(code.begin(), code.end(), [](char c) { return is_alnum(c) && c > '9'; })) { fold(code, out); return out; }
    std::vector<std::string> v{code};
    const auto add = [&](const std::string & s) {
        if (v.size() < kMaxVariants && std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
    };
    add(count_words(code, keys));
    for (const auto & r : kSpoken) {
        if (code.find(r.from[0]) == std::string::npos) continue;
        const std::string to = r.zh ? keys.of(r.to)[0] : r.to;
        for (size_t i = 0, n = v.size(); i < n; i++) add(replace_all(v[i], r.from, to));
    }
    for (auto & s : v) {                         // 剩下的符号不用打
        s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return !is_alnum(c); }), s.end());
        if (s.size() > 1) fold(s, out);
    }
    return out;
}

// 中英混合词的编码（hold住 holdzhu）对着文字拆开：字母照打，汉字按读音换算。对不上时照用原来的编码
std::vector<std::string> mixed_keys(const std::string & text, const std::string & code, const Tables & t, const Keys & keys) {
    std::vector<std::vector<std::string>> seq;
    std::function<bool(size_t, size_t)> walk = [&](size_t i, size_t p) {
        if (i >= text.size()) return p == code.size();
        const size_t n = utf8_size(text[i]), depth = seq.size();
        if (n == 1) {
            if (p < code.size() && lower(text.substr(i, 1))[0] == code[p]) {
                seq.push_back({std::string(1, code[p])});
                if (walk(i + 1, p + 1)) return true;
                seq.resize(depth);
            }
            return !is_alnum(text[i]) && walk(i + 1, p);
        }
        const std::string all = t.readings(std::string_view(text).substr(i, n));
        for (size_t b = 0; b < all.size();) {
            const size_t e = std::min(all.find(' ', b), all.size());
            if (code.compare(p, e - b, all, b, e - b) == 0) {
                seq.push_back(keys.of(all.substr(b, e - b)));
                if (walk(i + n, p + e - b)) return true;
                seq.resize(depth);
            }
            b = e + 1;
        }
        return false;
    };
    return walk(0, 0) ? combine(seq) : std::vector<std::string>{code};
}

// 中英混合词的编码里，汉字的拼音到哪里为止。英文开头的为 0
size_t latin_at(std::string_view key, std::string_view text) {
    size_t b = 0;
    while (b < text.size() && static_cast<unsigned char>(text[b]) >= 0x80) b++;
    if (b == 0 || b == text.size()) return 0;
    size_t e = b;
    while (e < text.size() && is_alnum(text[e])) e++;
    const size_t at = lower(std::string(key)).find(lower(std::string(text.substr(b, e - b))), 1);
    return at == std::string::npos ? 0 : at;
}

// OpenCC 的配置只用到 conversion_chain：数组里每一项是一组词典，取出其中的 file
std::vector<std::vector<std::string>> conversion_chain(const std::string & json) {
    std::vector<std::vector<std::string>> chain;
    size_t p = json.find("\"conversion_chain\"");
    if (p == std::string::npos || (p = json.find('[', p)) == std::string::npos) return chain;
    int depth = 0;
    std::string last;                            // 上一个字符串
    bool value = false;
    for (p++; p < json.size(); p++) {
        const char c = json[p];
        if (c == '{' || c == '[') { if (c == '{' && depth == 0) chain.emplace_back(); depth++; value = false; }
        else if (c == '}' || c == ']') { if (--depth < 0) break; }
        else if (c == ':') value = true;
        else if (c == ',') value = false;
        else if (c == '"') {
            const size_t e = json.find('"', p + 1);
            if (e == std::string::npos) break;
            const std::string s = json.substr(p + 1, e - p - 1);
            if (value && last == "file" && !chain.empty()) chain.back().push_back(s);
            last = s;
            p = e;
        }
    }
    return chain;
}

// 与 Rime 相同的提示：全角、半角长得很像的单个符号
const char * width_hint(const std::string & s) {
    if (s.empty() || utf8_size(s[0]) != s.size()) return "";
    uint32_t c = static_cast<unsigned char>(s[0]);
    if (s.size() > 1) {
        c &= s.size() == 2 ? 0x1Fu : s.size() == 3 ? 0x0Fu : 0x07u;
        for (size_t i = 1; i < s.size(); i++) c = c << 6 | (static_cast<unsigned char>(s[i]) & 0x3Fu);
    }
    static constexpr uint32_t kHalf[][2] = {{0x20, 0x7E}, {0xA2, 0xA3}, {0xA5, 0xA6}, {0xAC, 0xAC}, {0xAF, 0xAF}, {0x2985, 0x2986}, {0xFF61, 0xFFDC}, {0xFFE8, 0xFFEE}};
    static constexpr uint32_t kFull[][2] = {{0x2190, 0x2193}, {0x2502, 0x2502}, {0x25A0, 0x25A0}, {0x25CB, 0x25CB}, {0x3000, 0x3002}, {0x300C, 0x300D},
                                            {0x309B, 0x309C}, {0x30A1, 0x30FC}, {0x3131, 0x3164}, {0xFF01, 0xFF60}, {0xFFE0, 0xFFE6}};
    for (const auto & r : kHalf) if (c >= r[0] && c <= r[1]) return "〔半角〕";
    for (const auto & r : kFull) if (c >= r[0] && c <= r[1]) return "〔全角〕";
    return "";
}

}  // namespace

// ---------------------------------------------------------------- 转换

std::string Converter::convert(const std::string & text) const {
    std::string s = text;
    for (const auto & t : steps) {
        std::string out;
        for (size_t p = 0; p < s.size();) {
            TextTable::Range r = t->all(), hit;
            size_t len = 0;
            for (size_t e = p; e < s.size();) {
                const size_t n = std::min(utf8_size(s[e]), s.size() - e);
                r = t->narrow(r, e - p, std::string_view(s).substr(e, n));
                if (r.empty()) break;
                e += n;
                if (const auto x = t->exact(r, e - p); !x.empty()) { hit = x; len = e - p; }
            }
            if (len) {
                const std::string_view v = t->value(hit.begin);   // 几种写法取第一种
                out += v.substr(0, v.find(' '));
            } else {
                len = std::min(utf8_size(s[p]), s.size() - p);
                out.append(s, p, len);
            }
            p += len;
        }
        s = std::move(out);
    }
    return s;
}

std::vector<std::string> Converter::forms(const std::string & text) const {
    if (steps.size() == 1) {
        const auto r = steps[0]->equal(text);
        if (!r.empty()) {
            std::vector<std::string> v;
            const std::string_view all = steps[0]->value(r.begin);
            for (size_t p = 0; p < all.size();) {
                const size_t e = std::min(all.find(' ', p), all.size());
                if (e > p) v.emplace_back(all.substr(p, e - p));
                p = e + 1;
            }
            return v;
        }
    }
    std::string s = convert(text);
    return s == text ? std::vector<std::string>() : std::vector<std::string>{std::move(s)};
}

// ---------------------------------------------------------------- 加载

std::vector<std::string> dictionary_files(const std::string & name, const std::string & user_dir, const std::string & shared_dir, std::vector<config::Source> * seen) {
    std::vector<std::string> files, body;
    const std::string path = find_file({user_dir, shared_dir, {}, seen}, name + ".dict.yaml");
    if (path.empty()) return files;
    std::ifstream in(fs::u8path(path), std::ios::binary);
    bool imports = false;
    for (std::string l; std::getline(in, l) && l.compare(0, 3, "...") != 0;) {
        l.resize(l.find('#') == std::string::npos ? l.size() : l.find('#'));
        while (!l.empty() && (l.back() == ' ' || l.back() == '\r' || l.back() == '\t')) l.pop_back();
        const size_t b = l.find_first_not_of(" \t");
        if (b == std::string::npos) continue;
        if (l.compare(b, 2, "- ") != 0) { imports = l.compare(0, 14, "import_tables:") == 0; continue; }
        if (!imports) continue;
        const std::string f = find_file({user_dir, shared_dir, {}, seen}, l.substr(l.find_first_not_of(" \t\"'", b + 1)) + ".dict.yaml");
        if (!f.empty()) files.push_back(f);
    }
    files.push_back(path);                       // 自己的词条
    return files;
}

std::shared_ptr<const Tables> Tables::load(std::shared_ptr<const logic::ConfigReader> cfg, const Sources & src, const input::WordIndex & lex,
                                           const std::vector<std::string> & lex_files, const input::Spelling & spelling) {
    auto t = std::make_shared<Tables>();
    t->cfg_ = std::move(cfg);
    const logic::ConfigReader & c = *t->cfg_;
    const Keys keys(lex, spelling.spellings());
    const auto cached = [&](const std::string & what, const std::vector<std::string> & files, uint64_t salt, auto && fill) -> Table {
        if (files.empty()) return nullptr;
        return input::load_cached<TextTable>(input::cache_name(src.cache_dir, what, TextTable::format(), files, salt), TextTable::open, [&]() -> Table {
            TextTable::Builder b;
            fill(b);
            return b.size() ? b.build() : nullptr;
        });
    };
    for (const auto & v : spelling.spellings()) t->syllables_.insert(v.begin(), v.end());
    for (const auto & s : t->syllables_) {
        t->longest_ = std::max(t->longest_, s.size());
        for (size_t i = 1; i < s.size(); i++) t->heads_.insert(s.substr(0, i));
    }
    for (const auto & [name, to] : std::initializer_list<std::pair<const char *, float *>>{{"known", &t->latin_.known}, {"unknown", &t->latin_.unknown},
             {"letters", &t->latin_.letters}, {"lower", &t->latin_.lower}, {"lower_letter", &t->latin_.lower_letter},
             {"fix", &t->fix_.slip}, {"fix_rare", &t->fix_.rare}, {"fix_unsure", &t->fix_.unsure}})
        if (auto v = c.get_double(std::string("latin/") + name)) *to = static_cast<float>(*v);
    t->readings_ = cached("readings", lex_files, 0, [&](TextTable::Builder & b) {
        for (uint16_t i = 0; i < lex.syllable_count(); i++) {
            const auto words = lex.words(lex.descend(lex.all_codes(), i));
            for (uint32_t k = 0; k < words.count; k++) b.add(lex.word_text(words.begin + k), lex.syllable(i), lex.word_freq(words.begin + k));
        }
    });
    const std::string kTable = "table_translator@", kConvert = "simplifier@";
    for (const auto & entry : c.get_list("engine/translators")) {
        if (entry.compare(0, kTable.size(), kTable) != 0) continue;
        const std::string ns = entry.substr(kTable.size());
        const std::string dict = c.get_string(ns + "/dictionary").value_or(""), list = c.get_string(ns + "/user_dict").value_or("");
        const std::string prefix = c.get_string(ns + "/prefix").value_or("");
        if (!prefix.empty()) {                   // 拆字：部件读音以 ' 分隔
            t->parts_dict_ = dict;
            t->parts_prefix_ = prefix;
            t->parts_tag_ = c.get_string(ns + "/tag").value_or(ns);
            const auto files = dictionary_files(dict, src.user_dir, src.shared_dir, src.seen);
            t->parts_ = cached("parts", files, keys.stamp(), [&](TextTable::Builder & b) {
                for (const auto & f : files) each_row(f, true, [&](const auto & col) {
                    if (col.size() < 2) return;
                    std::vector<std::vector<std::string>> seq;
                    for (size_t p = 0; p <= col[1].size();) {
                        const size_t e = std::min(col[1].find('\'', p), col[1].size());
                        if (e > p) seq.push_back(keys.of(std::string(col[1].substr(p, e - p))));
                        p = e + 1;
                    }
                    for (const auto & k : combine(seq)) b.add(k, col[0], weight_of(col, 2));
                });
            });
        } else if (!dict.empty()) {              // 英文
            const auto files = dictionary_files(dict, src.user_dir, src.shared_dir, src.seen);
            t->english_ = cached("english", files, keys.stamp(), [&](TextTable::Builder & b) {
                for (const auto & f : files) each_row(f, true, [&](const auto & col) {
                    for (const auto & k : english_keys(std::string(col.size() > 1 ? col[1] : col[0]), keys)) b.add(k, col[0], weight_of(col, 2));
                });
            });
            const std::string file = find_file(src, "en_dicts/en_gloss.txt");   // 有中文意思的都是常用词
            t->common_ = cached("common", file.empty() ? std::vector<std::string>() : std::vector<std::string>{file}, 0, [&](TextTable::Builder & b) {
                each_row(file, false, [&](const auto & col) { if (col.size() > 1) b.add(col[0], "1"); });
            });
        } else if (c.get_bool(ns + "/enable_completion").value_or(true)) {   // 中英混合：各双拼的专用表由全拼的那份换算，不必另读
            const size_t cut = list.rfind("cn_en");
            const std::string file = find_file(src, (cut == std::string::npos ? list : list.substr(0, cut + 5)) + ".txt");
            t->mixed_ = cached("mixed", file.empty() ? std::vector<std::string>() : std::vector<std::string>{file}, keys.stamp(), [&](TextTable::Builder & b) {
                each_row(file, false, [&](const auto & col) {
                    if (col.size() < 2) return;
                    for (const auto & k : mixed_keys(std::string(col[0]), lower(std::string(col[1])), *t, keys)) b.add(k, col[0], weight_of(col, 2));
                });
            });
        } else {                                 // 自定义短语：用户随时会改，不留缓存
            const std::string file = find_file(src, list + ".txt");
            TextTable::Builder b;
            if (!file.empty()) each_row(file, false, [&](const auto & col) { if (col.size() > 1) b.add(col[1], col[0], weight_of(col, 2)); });
            if (b.size()) t->phrases_ = b.build();
        }
    }
    for (const auto & entry : c.get_list("engine/filters")) {
        if (entry.compare(0, kConvert.size(), kConvert) != 0) continue;
        const std::string ns = entry.substr(kConvert.size());
        const std::string file = c.get_string(ns + "/opencc_config").value_or("");
        Converter & x = ns == "emoji" ? t->emoji_ : t->traditional_;
        if (!x.steps.empty()) continue;
        x.option = c.get_string(ns + "/option_name").value_or(ns);
        for (const auto & group : conversion_chain(read_file(find_file(src, "opencc/" + file)))) {
            std::vector<std::string> files;
            for (const auto & f : group) {
                const std::string p = find_file(src, "opencc/" + f.substr(0, f.rfind('.')) + ".txt");
                if (!p.empty()) files.push_back(p);
            }
            const Table step = cached(ns, files, 0, [&](TextTable::Builder & b) {   // 同一个词以排在前面的词典为准
                int32_t rank = 0;
                for (const auto & f : files) {
                    each_row(f, false, [&](const auto & col) { if (col.size() > 1) b.add(col[0], col[1], rank); });
                    rank--;
                }
            });
            if (step) x.steps.push_back(step);
        }
    }
    return t;
}

// ---------------------------------------------------------------- 查询

std::string Tables::readings(std::string_view ch) const {
    std::string s;
    if (!readings_) return s;
    const auto r = readings_->equal(ch);
    for (uint32_t i = r.begin; i < r.end; i++) (s += s.empty() ? "" : " ") += readings_->value(i);
    return s;
}

// 以 code 开头、比它长的键，挑出最好的若干个：by_length 先看还差几个字母，再看权重
std::vector<uint32_t> Tables::best(const TextTable & t, const std::string & code, size_t limit, bool by_length) const {
    const auto r = t.prefix(code);
    std::vector<uint32_t> v;
    for (uint32_t i = t.exact(r, code.size()).end; i < r.end; i++) v.push_back(i);
    const auto rank = [&](uint32_t i) { return std::make_tuple(by_length ? t.key(i).size() : size_t{0}, -t.weight(i), i); };
    const size_t n = std::min(v.size(), limit);
    std::partial_sort(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(n), v.end(), [&](uint32_t a, uint32_t b) { return rank(a) < rank(b); });
    v.resize(n);
    return v;
}

std::vector<std::string> Tables::by_parts(const std::string & schema, const std::string & code, size_t limit) const {
    std::vector<std::string> out;
    if (!parts_ || schema != parts_dict_ || code.empty()) return out;
    std::unordered_set<std::string_view> seen;
    const auto add = [&](uint32_t i) { if (out.size() < limit && seen.insert(parts_->value(i)).second) out.emplace_back(parts_->value(i)); };
    const auto r = parts_->equal(code);
    for (uint32_t i = r.begin; i < r.end; i++) add(i);
    for (uint32_t i : best(*parts_, code, limit * 2, false)) add(i);   // 同一个字可能有几种拆法
    return out;
}

LetterModel::LetterModel(const TextTable & words) : p_(27 * 27 * 27) {
    std::vector<float> three(27 * 27 * 27), two(27 * 27), one(27);
    for (uint32_t i = 0, n = words.all().end; i < n; i++) {
        const std::string_view w = words.key(i);
        if (w.size() < 3 || !std::all_of(w.begin(), w.end(), [](char c) { return c >= 'a' && c <= 'z'; })) continue;
        int a = kEdge, b = kEdge;
        for (size_t k = 0; k <= w.size(); k++) {
            const int c = k < w.size() ? w[k] - 'a' : kEdge;
            three[static_cast<size_t>((a * 27 + b) * 27 + c)]++;
            two[static_cast<size_t>(b * 27 + c)]++;
            one[static_cast<size_t>(c)]++;
            a = b;
            b = c;
        }
    }
    constexpr float kBack = 5.f;                 // 见得少的向短一级的统计靠拢
    float all = 27;
    for (float n : one) all += n;
    for (size_t b = 0; b < 27; b++) {
        float nb = kBack;
        for (size_t c = 0; c < 27; c++) nb += two[b * 27 + c];
        for (size_t a = 0; a < 27; a++) {
            float nab = kBack;
            for (size_t c = 0; c < 27; c++) nab += three[(a * 27 + b) * 27 + c];
            for (size_t c = 0; c < 27; c++) {
                const float p2 = (two[b * 27 + c] + kBack * (one[c] + 1) / all) / nb;
                p_[(a * 27 + b) * 27 + c] = std::log((three[(a * 27 + b) * 27 + c] + kBack * p2) / nab);
            }
        }
    }
}

// 带大写的几乎一定是英文：词典里有的按常用词算，没有的看字母排得像不像一个完整的词，免得把后面的拼音也吞进来。
// 小写的只认词典里有的，越长越不像是拼音碰巧拼出来的；本身就是拼音的（women、made）不认
std::vector<input::Latin> Tables::latin(const std::string & code, uint32_t from, bool lower_too) const {
    constexpr uint32_t kMax = 24, kMinLower = 3;
    std::vector<input::Latin> out;
    if (!english_) return out;
    const uint32_t n = static_cast<uint32_t>(code.size());
    const auto letter = [&](uint32_t i) { return i < n && (is_upper(code[i]) || (code[i] >= 'a' && code[i] <= 'z')); };
    const bool any_upper = std::any_of(code.begin() + std::min(from, n), code.end(), is_upper);
    for (uint32_t b = from; b < n; b++) {
        if (!letter(b)) continue;
        const bool inside = b > from && letter(b - 1);
        // 大写起点：一串大写的开头，或其中紧跟小写的那个（GPTChat 的 C）。小写起点又带大写的，词典里就这么写才认（iPhone、macOS）
        const bool caps = is_upper(code[b]);
        if (caps ? inside && is_upper(code[b - 1]) && !(letter(b + 1) && !is_upper(code[b + 1])) : !lower_too && !any_upper) continue;
        TextTable::Range r = english_->all();
        std::string key;
        bool upper = false;
        int c1 = LetterModel::kEdge, c2 = LetterModel::kEdge;
        float like = 0;                          // 前缀的字母概率，取对数
        if (caps) std::call_once(letters_once_, [&] { letters_ = std::make_unique<const LetterModel>(*english_); });
        for (uint32_t e = b; e < n && e - b < kMax && letter(e); e++) {
            upper = upper || is_upper(code[e]);
            const char c = is_upper(code[e]) ? static_cast<char>(code[e] + 32) : code[e];
            r = english_->narrow(r, key.size(), std::string_view(&c, 1));
            key += c;
            if (!caps && r.empty()) break;
            if (caps) like += letters_->step(c1, c2, c - 'a');
            c1 = std::exchange(c2, c - 'a');
            const uint32_t len = e + 1 - b;
            const std::string typed = code.substr(b, len);
            if (upper) {
                auto hit = english_->exact(r, len);
                if (hit.empty()) {                       // 短缩写按大写存（API），只大写首字母也算
                    std::string all = typed;
                    for (char & x : all) if (x >= 'a' && x <= 'z') x = static_cast<char>(x - 32);
                    hit = english_->equal(all);
                }
                if (!caps) {
                    if (!hit.empty() && english_->value(hit.begin) == typed) out.push_back({b, e + 1, typed, latin_.known, true});
                } else if (len > 1 && !hit.empty()) {
                    // 词典写法带大写（GitHub）时以它为准，否则保留用户打的大小写
                    const std::string text(english_->value(hit.begin));
                    const bool own = std::none_of(text.begin(), text.end(), is_upper);
                    out.push_back({b, e + 1, text, latin_.known - (own ? 1 : 0), true});
                    if (text != typed) out.push_back({b, e + 1, typed, latin_.known - (own ? 0 : 1), true});
                } else {
                    out.push_back({b, e + 1, typed, latin_.unknown + latin_.letters * (like + letters_->step(c1, c2, LetterModel::kEdge)), true});
                }
            } else if (!caps && lower_too && len >= kMinLower && !r.empty()) {
                const auto hit = english_->exact(r, len);
                if (!hit.empty() && !pinyin(key)) out.push_back({b, e + 1, std::string(english_->value(hit.begin)), latin_.lower + latin_.lower_letter * static_cast<float>(len), false});
            }
        }
    }
    return out;
}

bool Tables::pinyin(const std::string & s, size_t least) const {
    std::vector<char> ok(s.size() + 1, 0);
    ok[0] = 1;
    for (size_t i = 0; i < s.size(); i++)
        for (size_t e = i + least; ok[i] && e <= s.size() && e - i <= 6; e++) if (syllables_.count(s.substr(i, e - i))) ok[e] = 1;
    return ok[s.size()];
}

std::vector<Extra> Tables::extras(const std::string & code, const std::string & tag) const {
    std::vector<Extra> out;
    std::unordered_set<std::string> seen;
    const auto add = [&](std::string text, Candidate::Kind kind, Extra::Place place) -> Candidate * {
        if (text.empty() || !seen.insert(text).second) return nullptr;
        Extra e;
        e.cand.text = std::move(text);
        e.cand.kind = kind;
        e.place = place;
        out.push_back(std::move(e));
        return &out.back().cand;
    };
    if (!tag.empty() && tag == parts_tag_) {
        for (auto & s : by_parts(parts_dict_, code.substr(std::min(parts_prefix_.size(), code.size())), kPartsShown)) {
            std::string hint = readings(s);
            if (auto * c = add(std::move(s), Candidate::Kind::Table, Extra::Place::Front)) c->comment = std::move(hint);
        }
        return out;
    }
    if (tag == "punct") {
        const std::string path = "punctuator/symbols/" + code;
        auto list = cfg_->get_list(path);
        if (list.empty()) if (auto one = cfg_->get_string(path)) list = {*one};
        for (auto & s : list) {
            const char * hint = width_hint(s);
            if (auto * c = add(std::move(s), Candidate::Kind::Symbol, Extra::Place::Front)) c->comment = hint;
        }
    } else if (!tag.empty()) {
        return out;
    }
    if (phrases_) {
        const auto r = phrases_->equal(code);
        for (uint32_t i = r.begin; i < r.end; i++) add(std::string(phrases_->value(i)), Candidate::Kind::UserTable, Extra::Place::Front);
    }
    const std::string folded = lower(code);
    const auto word = [&](const TextTable & t, uint32_t i, Extra::Place place, bool learn) {
        auto * c = add(std::string(t.value(i)), place == Extra::Place::Exact ? Candidate::Kind::Table : Candidate::Kind::TableMore, place);
        if (!c || !learn) return;
        c->word = {"/" + std::string(t.key(i)), c->text};
        c->parts = {c->word};
    };
    for (const auto place : {Extra::Place::Exact, Extra::Place::Tail}) {
        for (const Table & t : {english_, mixed_}) {
            if (!t) continue;
            const bool learn = t == english_;
            for (const std::string & key : {code, folded}) {
                if (place == Extra::Place::Exact) {
                    const auto r = t->equal(key);
                    for (uint32_t i = r.begin; i < r.end; i++) word(*t, i, place, learn);
                } else {
                    for (uint32_t i : best(*t, key, kCompletions, true)) {
                        // 英文部分还一个字母都没打：只是读音开头相同，不能抢在拼音词前面
                        const bool late = t == mixed_ && key.size() <= latin_at(t->key(i), t->value(i));
                        word(*t, i, late ? Extra::Place::Late : place, learn);
                    }
                }
                if (code == folded) break;
            }
        }
    }
    if (tag.empty() && out.empty()) return fixed_words(code);
    return out;
}

}  // namespace suzu::session
