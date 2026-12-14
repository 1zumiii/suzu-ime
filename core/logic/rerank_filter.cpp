// 本地小模型按上文重排候选（原 ai_rerank_filter.lua；原项目 zhanghaozhecn/rime-llm-rerank，署名许可）。
// 只移植统一排序（llm_rerank/ranker: unified，默认值）。各配置键：
//   code_pattern            触发的编码正则（全串匹配），默认 [a-z]{2,}
//   max_candidates          参与重排的候选数，默认 10；sentence_max_candidates 整句组的上限，默认 16
//   generate / gen_k        候选生成与每次生成的词数
//   fuzzy_penalty           靠模糊音凑出的候选扣分（统一排序用 unified/fp，这里只决定回放数据与旧参数）
//   stage2 / stage2_context_chars / stage2_min_rest  四字两阶段
//   lattice_*               整句词图神经束搜索；mixed_*  中英混输；typo_*  键盘误触纠错
//   long_sentence_chars / long_sentence_keep        长句只留前几条
//   badge / badge2 / badge_dim                      首选的注释标记
//   unified/<名字>          统一排序参数，见 rank_unified.h
// 上文：经 session_context 取得，默认是本会话内上屏的词；挂了上文接入层时优先用宿主光标前的文字。
// 隐私：默认不写含输入内容的文件。debug_latency 时只写 输入长度|毫秒|推理次数。
#include "logic/rerank_filter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <limits>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include "logic/clock.h"
#include "logic/context_text.h"
#include "logic/files.h"
#include "logic/json.h"
#include "logic/lua_sort.h"
#include "logic/mixed_preedit.h"
#include "logic/rank_unified.h"
#include "logic/utf8.h"

// 排序解释的观察点：只在 SUZU_RANK_EXPLAIN=1 的离线工具构建里编译，接收器为空时不记录。
// 观察点只读取已经算出的量，不改变候选、分数、顺序、门控、学习与日志。
#if SUZU_RANK_EXPLAIN
#include "logic/rank_explain.h"
#define SUZU_EX(...) do { if (::suzu::logic::RankExplain * ex_ = ::suzu::logic::rank_explain_sink()) { __VA_ARGS__; } } while (0)
#define SUZU_EX_GATE_PTR (::suzu::logic::rank_explain_sink() ? &::suzu::logic::rank_explain_sink()->gate : nullptr)
#else
#define SUZU_EX(...) do {} while (0)
#define SUZU_EX_GATE_PTR nullptr
#endif

namespace suzu::logic {

#if SUZU_RANK_EXPLAIN
RankExplain *& rank_explain_sink() {
    static thread_local RankExplain * p = nullptr;
    return p;
}
namespace {
ExplainItem ex_item(const Cand & c) {
    ExplainItem x;
    x.text = c.text; x.type = c.type; x.comment = c.comment; x.start = c.start; x.end = c.end; x.src = c.src;
    x.pinned = c.pinned;
    return x;
}
void ex_step(RankExplain * ex, const char * name, const std::vector<Cand> & v) {
    ExplainStep st;
    st.name = name;
    for (const auto & c : v) st.items.push_back(ex_item(c));
    ex->steps.push_back(std::move(st));
}
}  // namespace
#endif

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

struct CachedFilterConfig {
    FilterConfig cfg;
    uint64_t overrides_ver = 0;
    std::string user_dir;
};

// 配置按方案各存一份；运行时覆盖版本号变化时自动重读并清打分缓存
std::map<std::string, CachedFilterConfig> & configs() {
    static std::map<std::string, CachedFilterConfig> m;
    return m;
}

bool is_finite(double v) { return std::isfinite(v); }
bool valid_score(double v) { return std::isfinite(v) && v > -1e9; }

bool has_han(const std::string & t) { return has_han_wide(t); }
bool is_emoji_cand(const Cand & c) { return !has_han(c.text); }

std::string now_hms(const char * fmt) {
    std::time_t t = static_cast<std::time_t>(now_sec());
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, fmt, &tm);
    return buf;
}

// 下一个 UTF-8 字符的字节长度（Lua 模式 [\1-\127\194-\244][\128-\191]*）；不匹配返回 0
size_t char_len_at(const std::string & s, size_t i) {
    if (i >= s.size()) return 0;
    const auto c = static_cast<unsigned char>(s[i]);
    if (!((c >= 1 && c <= 127) || (c >= 194 && c <= 244))) return 0;
    size_t j = i + 1;
    while (j < s.size() && (static_cast<unsigned char>(s[j]) & 0xC0) == 0x80) j++;
    return j - i;
}
std::vector<std::string> lua_chars(const std::string & s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        size_t n = char_len_at(s, i);
        if (n == 0) { i++; continue; }   // gmatch 跳过不匹配的字节
        out.push_back(s.substr(i, n));
        i += n;
    }
    return out;
}

int common_chars(const std::string & a, const std::string & b) {
    int n = 0;
    size_t i = 0;
    while (i < a.size() && i < b.size()) {
        size_t len = char_len_at(a, i);
        if (len == 0 || b.compare(i, len, a, i, len) != 0) break;
        n++;
        i += len;
    }
    return n;
}

std::string tail_chars(const std::string & s, int n) {
    const int len = utf8_len(s);
    if (len < 0 || len <= n) return s;
    return utf8_last(s, n);
}

bool lower_alpha_quote_space(const std::string & s) {   // ^[a-z' ]+$
    if (s.empty()) return false;
    for (char c : s) if (!((c >= 'a' && c <= 'z') || c == '\'' || c == ' ')) return false;
    return true;
}
bool lower_alpha_quote(const std::string & s) {          // ^[a-z']+$
    if (s.empty()) return false;
    for (char c : s) if (!((c >= 'a' && c <= 'z') || c == '\'')) return false;
    return true;
}
bool alpha_quote(const std::string & s) {                // ^[%a']+$
    if (s.empty()) return false;
    for (char c : s) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '\'')) return false;
    return true;
}
bool has_upper(const std::string & s) {
    for (char c : s) if (c >= 'A' && c <= 'Z') return true;
    return false;
}
bool has_alpha(const std::string & s) {
    for (char c : s) if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
    return false;
}
bool is_w_or_p(unsigned char c) { return c < 128 && (std::isalnum(c) || std::ispunct(c)); }

// 中文与英文、数字、标点之间加空格（原 mixed_spaces 的两次 gsub）
std::string mixed_spaces(const std::string & s) {
    std::string a;
    size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c >= 0xE4 && c <= 0xE9) {
            size_t j = i + 1;
            while (j < s.size() && (static_cast<unsigned char>(s[j]) & 0xC0) == 0x80) j++;
            if (j < s.size() && is_w_or_p(static_cast<unsigned char>(s[j]))) {
                a += s.substr(i, j - i);
                a += ' ';
                a += s[j];
                i = j + 1;
                continue;
            }
        }
        a += s[i];
        i++;
    }
    std::string b;
    i = 0;
    while (i < a.size()) {
        const auto c = static_cast<unsigned char>(a[i]);
        if (is_w_or_p(c) && i + 1 < a.size()) {
            const auto d = static_cast<unsigned char>(a[i + 1]);
            if (d >= 0xE4 && d <= 0xE9) {
                b += a[i];
                b += ' ';
                b += a[i + 1];
                i += 2;
                continue;
            }
        }
        b += a[i];
        i++;
    }
    return b;
}

std::string to_lower(std::string s) {
    for (auto & c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}
std::string replace_all(std::string s, const std::string & a, const std::string & b) {
    size_t p = 0;
    while ((p = s.find(a, p)) != std::string::npos) { s.replace(p, a.size(), b); p += b.size(); }
    return s;
}

// 调试日志里代替候选文字的短哈希（32 位 FNV-1a，十六进制）
std::string fnv8(const std::string & s) {
    uint32_t h = 2166136261u;
    for (unsigned char ch : s) { h ^= ch; h *= 16777619u; }
    char b[9];
    std::snprintf(b, sizeof b, "%08x", h);
    return b;
}

// 一个候选的全部特征（回放数据里的字段）
struct RFeat {
    Feat f;
    std::string t, ty;
    std::optional<int> o;           // 在整个候选窗里的位次
    std::optional<double> q;        // Rime quality
    std::optional<int> mr;          // 模型名次
    std::optional<int> dw_int;      // 词典权重（整数）
    bool gen = false;
    std::optional<int> gr;
    std::optional<int> inr;
    bool spl = false;
    bool has_fz = true, has_wd = true;
    Cand cand;                      // 对应的候选
};

JValue feat_json(const RFeat & x) {
    JValue o = JValue::object();
    o.set("t", JValue::str(x.t));
    if (x.o) o.set("o", JValue::integer(*x.o));
    o.set("ty", JValue::str(x.ty));
    if (x.q) o.set("q", JValue::number(*x.q));
    if (x.f.s) o.set("s", JValue::number(*x.f.s));
    if (x.mr) o.set("mr", JValue::integer(*x.mr));
    o.set("fq", JValue::number(x.f.fq));
    if (x.dw_int) o.set("dw", JValue::integer(*x.dw_int));
    o.set("pr", JValue::number(x.f.pr));
    o.set("ch", JValue::number(x.f.ch));
    o.set("fz", JValue::integer(x.f.fz ? 1 : 0));
    o.set("wd", JValue::integer(x.f.wd ? 1 : 0));
    o.set("r", JValue::integer(x.f.r));
    o.set("rec", JValue::integer(static_cast<int64_t>(x.f.rec)));
    if (x.gen) o.set("gen", JValue::integer(1));
    if (x.gr) o.set("gr", JValue::integer(*x.gr));
    if (x.inr) o.set("inr", JValue::integer(*x.inr));
    if (x.spl) o.set("spl", JValue::integer(1));
    if (x.f.stk) o.set("stk", JValue::integer(1));
    return o;
}

JValue params_json(const UnifiedParams & p) {
    JValue o = JValue::object();
    const double v[] = {p.alpha, p.beta, p.dw_unknown, p.mu, p.fb, p.pg, p.cg, p.fp, p.lam_max, p.lam_ctx_full,
                        p.lam_short, p.top_gate, p.short_chars, p.short_gate, p.nc_min_chars, p.stick};
    const auto & n = UnifiedParams::names();
    for (size_t i = 0; i < n.size(); i++) o.set(n[i], JValue::number(v[i]));
    return o;
}

struct MappedCand {
    Cand c;
    std::string anchor;  // 词键：插在这个词后
    bool head = false;   // 拼音键：插在首选后
};

// 把候选映射放回排好的候选里：拼音键的放在首选后，词键的放在锚点词后（锚点没了就放到最后）。
// 同文字的候选已排在目标位置之前就不再放，排在之后的去掉（只留映射的这一个）
std::vector<Cand> place_mapped(std::vector<Cand> cap, const std::vector<MappedCand> & mapped) {
    for (const auto & m : mapped) {
        size_t pos = cap.size();
        if (m.head) {
            pos = cap.empty() ? 0 : 1;
            while (pos < cap.size() && cap[pos].type == "emoji_custom_head") pos++;
        } else {
            for (size_t i = 0; i < cap.size(); i++) {
                if (cap[i].text == m.anchor) {
                    pos = i + 1;
                    while (pos < cap.size() && cap[pos].type == "emoji_custom") pos++;
                    break;
                }
            }
        }
        bool before = false;
        for (size_t i = 0; i < pos && i < cap.size(); i++) {
            if (cap[i].text == m.c.text) { before = true; break; }
        }
        if (before) continue;
        for (size_t i = cap.size(); i-- > pos;) {
            if (cap[i].text == m.c.text) cap.erase(cap.begin() + static_cast<std::ptrdiff_t>(i));
        }
        cap.insert(cap.begin() + static_cast<std::ptrdiff_t>(std::min(pos, cap.size())), m.c);
    }
    return cap;
}

}  // namespace

// ---------------------------------------------------------------- 上文

std::string session_context(SessionHost & /*host*/, SessionState & st, AiBackend * ai, const std::string & extra) {
    std::string base;
    for (const auto & h : st.history) base += h;
    if (!st.app_ctx) return base;
    // 上文接入层：先读宿主光标前的文字，截完不足 2 个汉字时退回上屏历史
    if (!st.history_mode && ai && ai->has_host_context()) {
        auto t = ai->llm_context();
        if (t && t->size() + extra.size() > 0) {
            std::string c = clean_context(strip_spaces(*t + extra));
            if (han_count(c) >= 2) return c;
        }
    }
    return clean_context(base + extra);
}

// ---------------------------------------------------------------- 过滤器内部

struct RerankFilter::Impl {
    RerankFilter & f;
    SessionHost & host;
    SessionState & st;
    AiBackend * llm;
    const FilterConfig & cfg;
    Shared & sh = shared();

    // 调试标志（只含数字与原因码）
    struct Flags {
        std::string s1, s2, shr, nfw;
        std::optional<double> mg;
        int gated = 0, mtop = 0;   // mtop：模型首位（门控前）在候选窗里的位次，-1 = 生成的候选
        std::string bt;            // 不用模型时的首位（λ=0 的统一排序）
        std::string prof;          // 分阶段耗时与状态（只在 debug_latency 时写进日志）
        std::optional<JValue> rp;
        std::vector<SelectInfo::Nat> nat;
        bool has_nat = false;
    } flags;
    bool gen_off = false;
    bool pinned_head = false;   // 最前面有置顶候选：重排后的首位不是最终首位，不挂模型标记
    const std::chrono::steady_clock::time_point t_start = std::chrono::steady_clock::now();
    double ms_since(std::chrono::steady_clock::time_point t) const {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
    }
    // 分阶段记录：名称=耗时/状态/条数；状态 ok、to（这一段有超时）、no（没有结果）
    void pmark(const char * k, std::chrono::steady_clock::time_point t, long long to0, bool got, int cnt = -1) {
        if (!cfg.debug_latency) return;
        const long long to1 = llm ? llm->timeouts() : 0;
        char b[96];
        std::snprintf(b, sizeof b, " %s=%.1f/%s/%d", k, ms_since(t), to1 > to0 ? "to" : got ? "ok" : "no", cnt);
        flags.prof += b;
    }
    long long tos() const { return llm ? llm->timeouts() : 0; }

    Impl(RerankFilter & f_, const FilterConfig & c)
        : f(f_), host(f_.host_), st(f_.st_), llm(f_.ai_), cfg(c) {}

    void append_line(const std::string & name, const std::string & line) {
        const std::string ud = host.user_dir();
        if (ud.empty()) return;
        append_text(ud + "/" + name, line + "\n");
    }
    void dbg(const std::string & msg) {
        if (cfg.debug_latency) append_line("llm_errors.txt", now_hms("%H:%M:%S") + " " + msg);
    }

    bool opt_off(const char * name) { return host.get_option(name); }

    UnifiedParams personal_params(const UnifiedParams & p) {
        UnifiedParams q = p;
        if (opt_off("suzu_recent_off")) q.mu = 0;
        if (opt_off("suzu_pairs_off")) q.pg = 0;
        if (opt_off("suzu_corr_off")) q.cg = 0;
        return q;
    }

    bool weird(const std::string & t) { return sh.weird.has(t); }
    bool drawable(const std::string & t) { return !sh.glyph.bad(t); }

    // ------------------------------------------------ 读音
    std::optional<std::vector<std::string>> reverse_readings(const std::string & ch) {
        const std::string dict = sh.reverse_dict.empty() ? "suzu" : sh.reverse_dict;
        auto v = host.reverse_lookup(dict, ch);
        if (!v || v->empty()) return std::nullopt;
        std::string s = replace_all(to_lower(*v), "v", "u");
        std::vector<std::string> list;
        std::string cur;
        for (char c : s) {
            if (c >= 'a' && c <= 'z') cur += c;
            else if (!cur.empty()) { list.push_back(cur); cur.clear(); }
        }
        if (!cur.empty()) list.push_back(cur);
        if (list.empty()) return std::nullopt;
        return list;
    }

    static std::optional<std::vector<std::vector<std::string>>> comment_syllables(const std::string & cm0) {
        if (cm0.empty()) return std::nullopt;
        static const std::unordered_map<std::string, std::string> kTone = {
            {"ā", "a"}, {"á", "a"}, {"ǎ", "a"}, {"à", "a"}, {"ē", "e"}, {"é", "e"}, {"ě", "e"}, {"è", "e"},
            {"ī", "i"}, {"í", "i"}, {"ǐ", "i"}, {"ì", "i"}, {"ō", "o"}, {"ó", "o"}, {"ǒ", "o"}, {"ò", "o"},
            {"ū", "u"}, {"ú", "u"}, {"ǔ", "u"}, {"ù", "u"}, {"ǖ", "u"}, {"ǘ", "u"}, {"ǚ", "u"}, {"ǜ", "u"}, {"ü", "u"},
        };
        std::string cm = replace_all(replace_all(cm0, "［", ""), "］", "");
        std::string o;
        size_t i = 0;
        while (i < cm.size()) {
            if (static_cast<unsigned char>(cm[i]) >= 128) {
                size_t j = i;
                while (j < cm.size() && static_cast<unsigned char>(cm[j]) >= 128) j++;
                auto it = kTone.find(cm.substr(i, j - i));
                o += it != kTone.end() ? it->second : std::string("\x01");
                i = j;
            } else {
                o += cm[i++];
            }
        }
        cm = replace_all(to_lower(o), "v", "u");
        if (!lower_alpha_quote_space(cm)) return std::nullopt;
        std::vector<std::vector<std::string>> sylls;
        std::string cur;
        for (char c : cm) {
            if (c >= 'a' && c <= 'z') cur += c;
            else if (!cur.empty()) { sylls.push_back({cur}); cur.clear(); }
        }
        if (!cur.empty()) sylls.push_back({cur});
        if (sylls.empty()) return std::nullopt;
        return sylls;
    }

    std::optional<std::vector<std::vector<std::string>>> reverse_syllables(const std::string & text) {
        std::vector<std::vector<std::string>> sylls;
        for (const auto & ch : lua_chars(text)) {
            if (sylls.size() >= 12) return std::nullopt;
            auto rd = reverse_readings(ch);
            if (!rd) return std::nullopt;
            sylls.push_back(*rd);
        }
        if (sylls.empty()) return std::nullopt;
        return sylls;
    }

    bool homophones(const std::string & a, const std::string & b) {
        if (utf8_len(a) != utf8_len(b)) return false;
        auto ca = lua_chars(a), cb = lua_chars(b);
        if (ca.size() != cb.size()) return false;
        for (size_t i = 0; i < ca.size(); i++) {
            if (ca[i] == cb[i]) continue;
            auto ra = reverse_readings(ca[i]), rb = reverse_readings(cb[i]);
            if (!ra || !rb) return false;
            bool hit = false;
            for (auto & x : *ra) for (auto & y : *rb) if (x == y) hit = true;
            if (!hit) return false;
        }
        return true;
    }

    // 候选读音与输入的对应。Loose：每个音节可只取前缀（简拼、未打完的音节），与 Rime 的补全和派生拼写口径接近；
    // Strict：每个音节要么打全，要么只打声母（b、zh 等），即 Suzu 词典索引自己能切出来的写法；
    // TailPrefix：同 Strict，只有最后一个音节可以只打了前缀（还没打完）。读音拿不到时返回空。
    enum class Spell { Loose, Strict, TailPrefix };
    std::optional<bool> reading_match(const Cand & c, const std::string & input, Spell mode) {
        auto sylls = comment_syllables(c.comment);
        if (!sylls) sylls = reverse_syllables(c.text);
        if (!sylls) return std::nullopt;
        std::string seg = input;
        if (c.end > c.start) seg = input.substr(std::min(c.start, input.size()), c.end - c.start);
        std::string s2;
        for (char ch : to_lower(seg)) if (ch >= 'a' && ch <= 'z') s2 += ch;
        seg = replace_all(s2, "v", "u");
        if (seg.empty()) return std::nullopt;
        const auto & sy = *sylls;
        auto len_ok = [&](const std::string & opt, size_t len, size_t i) {
            if (mode == Spell::Loose || len == opt.size() || len == 1) return true;
            if (mode == Spell::TailPrefix && i + 1 == sy.size()) return true;
            return len == 2 && opt.size() > 2 && opt[1] == 'h' && (opt[0] == 'z' || opt[0] == 'c' || opt[0] == 's');
        };
        std::function<bool(size_t, size_t)> m = [&](size_t i, size_t pos) -> bool {
            if (i >= sy.size()) return pos == seg.size();
            for (const auto & opt : sy[i]) {
                for (size_t len = 1; len <= opt.size(); len++) {
                    if (pos + len <= seg.size() && seg.compare(pos, len, opt, 0, len) == 0 && len_ok(opt, len, i) &&
                        m(i + 1, pos + len))
                        return true;
                }
            }
            return false;
        };
        return m(0, 0);
    }

    bool fuzzy_raw(const Cand & c, const std::string & input) {
        auto r = reading_match(c, input, Spell::Loose);
        return r && !*r;
    }

    // ------------------------------------------------ 杂项
    bool english_input(const std::vector<Cand> & orig, const std::string & input) {
        std::string key;
        for (char c : input) if (c != '\'' && c != ' ') key += c;
        for (size_t i = 0; i < orig.size() && i < 10; i++) {
            const Cand & c = orig[i];
            if (has_han(c.text)) continue;
            const bool full = c.end == input.size();
            if (full && i == 0) return true;
            if (full) {
                std::string t;
                for (char x : c.text) if (x != ' ') t += x;
                if (to_lower(t) == key) return true;
            }
        }
        return false;
    }

    std::optional<std::string> full_preedit(const std::vector<Cand> & cands, const std::string & input,
                                            const std::string * text) {
        std::optional<std::string> best;
        int best_n = -1;
        for (const auto & c : cands) {
            if (c.end == input.size() && !c.preedit.empty()) {
                if (!text) return c.preedit;
                const int n = common_chars(c.text, *text);
                if (n > best_n) { best = c.preedit; best_n = n; }
            }
        }
        return best;
    }

    Cand new_cand(const std::string & type, size_t start, size_t end, const std::string & text,
                  const std::string & comment, const std::optional<std::string> & pe) {
        Cand c;
        c.type = type;
        c.start = start;
        c.end = end;
        c.text = text;
        c.comment = comment;
        if (pe) c.preedit = *pe;
        c.src = -1;
        return c;
    }

    bool long_sentence(const Cand & c, const std::string & input) {
        if (c.type != "sentence" || c.end != input.size()) return false;
        int n = utf8_len(c.text);
        return (n < 0 ? 0 : n) >= cfg.long_sentence_chars;
    }

    int cand_limit(bool is_sentence) {
        int want = cfg.max_candidates;
        if (is_sentence && cfg.sentence_max_candidates > want) want = cfg.sentence_max_candidates;
        if (sh.cand_cap && *sh.cand_cap < want) return *sh.cand_cap;
        return want;
    }

    std::optional<std::unordered_map<std::string, double>> get_scores(const ScoreOutcome & r,
                                                                    const std::vector<std::string> & cands) {
        for (const auto & t : cands) {
            auto it = r.scores.find(t);
            if (it == r.scores.end() || !is_finite(it->second)) return std::nullopt;
        }
        return r.scores;
    }

    double word_freq_eff(const std::string & w) { return sh.freq.eff(w); }
    std::optional<int> word_dw(const std::string & w) {
        if (!llm || !llm->has_word_freq()) return std::nullopt;
        return llm->word_freq(w);
    }
    double pp_eff(const std::optional<std::string> & prev, const std::string & w) {
        return prev ? sh.pairs.eff(*prev, w) : 0;
    }
    double pp_choice(const std::optional<std::string> & prev, const std::string & input, const std::string & w) {
        return prev ? sh.pairs.choice_eff(*prev, input, w) : 0;
    }

    std::optional<std::pair<std::string, std::string>> stick_anchor(const std::string & input) {
        if (!st.rerank) return std::nullopt;
        auto prev = st.rerank->top;
        if (prev && prev->input == input) prev = st.rerank->prev;
        if (!prev || !prev->full || input.size() <= prev->input.size() ||
            input.compare(0, prev->input.size(), prev->input) != 0)
            return std::nullopt;
        auto ch = utf8_chars(prev->text);
        if (ch.size() < 3) return std::nullopt;
        std::string anchor;
        for (size_t i = 0; i + 1 < ch.size(); i++) anchor += ch[i];
        return std::make_pair(anchor, prev->text);
    }

    // ------------------------------------------------ 第二阶段
    std::optional<std::string> second_stage(const std::string & context, const std::string & w1,
                                            const std::string & rest) {
        if (!llm || rest.empty()) return std::nullopt;
        bool ok = false;
        auto res = host.query(rest, QuerySegment::Current, 60, ok);
        if (!ok) return std::nullopt;
        std::vector<std::string> cands2;
        std::unordered_set<std::string> seen;
        const int lim = cand_limit(false);
        for (const auto & c : res) {
            if (c.end >= rest.size()) {
                const std::string & txt = c.text;
                if (!txt.empty() && !seen.count(txt) && !weird(txt) && drawable(txt)) {
                    seen.insert(txt);
                    cands2.push_back(txt);
                    if (static_cast<int>(cands2.size()) >= lim) break;
                }
            }
        }
        if (cands2.empty()) return std::nullopt;
        if (cands2.size() == 1) return cands2[0];
        sh.infer_n++;
        ScoreOutcome r = llm->score(tail_chars(context + w1, cfg.stage2_context_chars), cands2, true);
        if (!r.ok || r.rank.empty()) return cands2[0];
        std::string best = r.rank[0];
        std::optional<double> best_t;
        for (const auto & w : cands2) {
            auto it = r.scores.find(w);
            if (it != r.scores.end() && valid_score(it->second)) {
                const double t = it->second + cfg.freq_beta * std::log(1 + word_freq_eff(w));
                if (!best_t || t > *best_t) { best_t = t; best = w; }
            }
        }
        return best;
    }

    // ------------------------------------------------ 回放特征
    std::vector<RFeat> replay_cands(const std::vector<Cand> & group, const std::vector<int> & pos, int n,
                                    const std::unordered_map<std::string, int> & mrank,
                                    const std::unordered_map<std::string, double> & scores, const std::string & input,
                                    const std::optional<std::string> & prev_any) {
        const bool hv = st.rank_hints.valid && st.rank_hints.input == input;
        std::vector<int> idx(n);
        for (int i = 0; i < n; i++) idx[i] = i;
        auto key = [&](int a) {
            if (hv) {
                auto it = st.rank_hints.ro.find(group[a].text);
                if (it != st.rank_hints.ro.end()) return it->second;
            }
            return 1000 + a + 1;
        };
        std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) {
            const int ka = key(a), kb = key(b);
            if (ka != kb) return ka < kb;
            return a < b;
        });
        std::vector<int> rank(n);
        for (int k = 0; k < n; k++) rank[idx[k]] = k + 1;
        std::vector<RFeat> list(n);
        for (int i = 0; i < n; i++) {
            const Cand & c = group[i];
            RFeat & x = list[i];
            x.t = c.text;
            x.o = pos[i];
            x.ty = c.type;
            if (is_finite(c.quality)) x.q = c.quality;
            auto it = scores.find(c.text);
            if (it != scores.end() && valid_score(it->second)) x.f.s = it->second;
            auto mi = mrank.find(c.text);
            if (mi != mrank.end()) x.mr = mi->second;
            x.f.fq = word_freq_eff(c.text);
            x.dw_int = word_dw(c.text);
            if (x.dw_int) x.f.dw = *x.dw_int;
            x.f.pr = pp_eff(prev_any, c.text);
            x.f.ch = pp_choice(prev_any, input, c.text);
            x.f.fz = fuzzy_raw(c, input);
            x.f.wd = weird(c.text);
            x.f.r = rank[i];
            if (hv && st.rank_hints.rec.count(c.text)) x.f.rec = 1;
            x.cand = c;
        }
        return list;
    }

    RFeat new_feat(Cand cand, bool native, std::optional<double> s, int r,
                   const std::string & input, const std::optional<std::string> & prev_any, bool hv) {
        RFeat x;
        const auto & w = cand.text;
        x.t = w;
        x.f.s = s;
        x.ty = cand.type;
        x.f.r = r;
        // 上限外的原生候选经生成或词图补入时，沿用原候选的读音和覆盖范围。
        x.inr = native ? 1 : 0;
        x.f.fz = native && fuzzy_raw(cand, input);
        x.dw_int = word_dw(w);
        if (x.dw_int) x.f.dw = *x.dw_int;
        x.f.fq = word_freq_eff(w);
        x.f.pr = pp_eff(prev_any, w);
        x.f.ch = pp_choice(prev_any, input, w);
        if (hv && st.rank_hints.rec.count(w)) x.f.rec = 1;
        x.cand = std::move(cand);
        return x;
    }

    // ------------------------------------------------ 候选生成
    std::unordered_set<int> add_generated(std::vector<RFeat> & feats, const std::vector<Cand> & all, int n,
                                          bool has_model, std::optional<size_t> best_e, const std::string & input,
                                          const std::string & context, std::optional<JValue> & rp,
                                          const std::optional<std::vector<GenWord>> & pre, bool pre_tried) {
        std::unordered_set<int> skip_tail;
        if (!(cfg.generate && !gen_off && has_model && best_e && *best_e == input.size() && llm &&
              llm->has_generate()))
            return skip_tail;
        std::optional<std::vector<GenWord>> gl = pre;
        bool okg = true;
        if (pre_tried && !pre) {
            gl.reset();   // 合并请求里已经试过，没生成出来
            okg = false;
        } else if (!gl) {
            GenOutcome g = llm->generate(context, input, cfg.gen_k, false);
            if (g.ok) gl = g.words; else okg = false;
        }
        if (rp) rp->set("gen", JValue::integer(okg && gl ? static_cast<int64_t>(gl->size()) : -1));
        if (!okg || !gl) return skip_tail;
        std::unordered_map<std::string, int> have, pos;
        for (size_t i = 0; i < feats.size(); i++) have[feats[i].t] = static_cast<int>(i);   // 同文字时后者为准
        for (size_t i = 0; i < all.size(); i++) pos.emplace(all[i].text, static_cast<int>(i) + 1);
        const bool hv = st.rank_hints.valid && st.rank_hints.input == input;
        const auto prev_any = sh.pairs.prev();
        const size_t st0 = all.empty() ? 0 : all[0].start;
        for (const auto & g : *gl) {
            auto hi = have.find(g.w);
            if (hi != have.end()) {
                feats[hi->second].gen = true;
                feats[hi->second].gr = g.r;
            } else if (!weird(g.w) && drawable(g.w)) {
                auto pi = pos.find(g.w);
                Cand cand;
                int i = 0;
                if (pi != pos.end()) {
                    i = pi->second;
                    cand = all[i - 1];
                    skip_tail.insert(i);
                } else {
                    cand = new_cand("phrase", st0, input.size(), g.w, "", full_preedit(all, input, &g.w));
                }
                RFeat x = new_feat(std::move(cand), i != 0, g.s, i ? i : std::max(g.r, n + 1), input, prev_any, hv);
                x.gen = true;
                x.gr = g.r;
                feats.push_back(std::move(x));
                have[g.w] = static_cast<int>(feats.size()) - 1;
            }
        }
        return skip_tail;
    }

    // ------------------------------------------------ 词图整句
    void add_lattice(std::vector<RFeat> & feats, const std::vector<Cand> & all, int n, bool has_model,
                     std::optional<size_t> best_e, int cc, const std::string & input, const std::string & context,
                     std::unordered_set<int> & skip_tail) {
        if (!(has_model && best_e && *best_e == input.size() && llm && llm->has_lattice())) return;
        if (cc < cfg.lattice_min_chars) return;
        int beam = cfg.lattice_beam ? *cfg.lattice_beam : (llm->is_daemon() ? 1 : 2);
        if (beam <= 0) return;
        const auto tl = std::chrono::steady_clock::now();
        const long long tl0 = tos();
        auto ll = llm->lattice(context, input, beam, cfg.lattice_homophones, cfg.lattice_budget_ms, cfg.lattice_abbrev,
                               cfg.lattice_async);
        pmark("lat", tl, tl0, ll && !ll->empty(), ll ? static_cast<int>(ll->size()) : -1);
        if (!ll || ll->empty()) return;
        std::unordered_set<std::string> have;
        std::unordered_map<std::string, int> pos;
        for (auto & x : feats) have.insert(x.t);
        for (size_t i = 0; i < all.size(); i++) pos.emplace(all[i].text, static_cast<int>(i) + 1);
        std::vector<std::string> novel;
        std::unordered_map<std::string, double> fallback;
        for (const auto & item : *ll) {
            const std::string & w = item.w;
            if (!w.empty() && !have.count(w) && !weird(w) && drawable(w)) {
                novel.push_back(w);
                fallback[w] = item.s;
            }
        }
        if (novel.empty()) return;
        std::unordered_map<std::string, double> novel_scores;
        if (!all.empty()) {
            std::vector<std::string> req{all[0].text};
            for (auto & w : novel) req.push_back(w);
            const auto tn = std::chrono::steady_clock::now();
            const long long tn0 = tos();
            ScoreOutcome r = llm->score(context, req, false);
            pmark("lnov", tn, tn0, r.ok, static_cast<int>(novel.size()));
            if (r.ok) {
                if (auto s = get_scores(r, novel)) novel_scores = *s;
            }
        }
        const bool hv = st.rank_hints.valid && st.rank_hints.input == input;
        const auto prev_any = sh.pairs.prev();
        const size_t st0 = all.empty() ? 0 : all[0].start;
        int extra_rank = n;
        for (const auto & w : novel) {
            std::optional<double> s;
            auto it = novel_scores.find(w);
            if (it != novel_scores.end() && it->second > -1e9) s = it->second;
            else if (fallback[w] > -1e9) s = fallback[w];
            if (!s) continue;
            auto pi = pos.find(w);
            Cand cand;
            int i = 0;
            if (pi != pos.end()) {
                i = pi->second;
                cand = all[i - 1];
                skip_tail.insert(i);
            } else {
                cand = new_cand("sentence", st0, input.size(), w, "", full_preedit(all, input, &w));
            }
            extra_rank++;
            feats.push_back(new_feat(std::move(cand), i != 0, s, i ? i : extra_rank, input, prev_any, hv));
            have.insert(w);
        }
    }

    // ------------------------------------------------ 前缀稳定性的拼接
    void add_spliced(std::vector<RFeat> & feats, const std::vector<Cand> & all, int n, bool has_model,
                     const std::string & input, const std::string & context, const std::string & anchor,
                     const std::string & head) {
        for (auto & x : feats) if (x.t.compare(0, anchor.size(), anchor) == 0) return;
        std::unordered_set<std::string> have;
        for (auto & x : feats) have.insert(x.t);
        std::vector<int> pool(feats.size());
        for (size_t i = 0; i < feats.size(); i++) pool[i] = static_cast<int>(i);
        lua_sort(pool, [&](int a, int b) {
            const auto & sa = feats[a].f.s;
            const auto & sb = feats[b].f.s;
            if (sa && sb && *sa != *sb) return *sa > *sb;
            if (sa.has_value() != sb.has_value()) return sa.has_value();
            return feats[a].f.r < feats[b].f.r;
        });
        std::vector<std::string> made;
        std::unordered_map<std::string, int> src;
        for (size_t k = 0; k < pool.size() && k < 4; k++) {
            const RFeat & x = feats[pool[k]];
            auto xc = utf8_chars(x.t);
            for (const std::string * h : {&head, &anchor}) {
                const size_t kk = static_cast<size_t>(std::max(0, utf8_len(*h)));
                if (xc.size() > kk) {
                    std::string front, back;
                    for (size_t j = 0; j < xc.size(); j++) (j < kk ? front : back) += xc[j];
                    const std::string w = *h + back;
                    if (!have.count(w) && homophones(front, *h) && !weird(w) && drawable(w)) {
                        have.insert(w);
                        made.push_back(w);
                        src[w] = pool[k];
                        break;
                    }
                }
            }
        }
        if (made.empty()) return;
        std::unordered_map<std::string, double> sc;
        if (has_model && llm && !all.empty()) {
            std::vector<std::string> req{all[0].text};
            for (auto & w : made) req.push_back(w);
            ScoreOutcome r = llm->score(context, req, false);
            if (r.ok) {
                if (auto s = get_scores(r, made)) sc = *s;
            }
        }
        const size_t st0 = all.empty() ? 0 : all[0].start;
        int extra = static_cast<int>(feats.size());
        for (const auto & w : made) {
            std::optional<double> s;
            auto it = sc.find(w);
            if (it != sc.end() && valid_score(it->second)) s = it->second;
            if (has_model && !s) continue;
            const Cand & base = feats[src[w]].cand;
            std::optional<std::string> pe;
            if (!base.preedit.empty()) pe = base.preedit; else pe = full_preedit(all, input, &w);
            Cand c = new_cand("sentence", st0, input.size(), w, "", pe);
            extra++;
            RFeat x;
            x.t = w;
            x.f.s = s;
            x.ty = "sentence";
            x.f.r = std::max(extra, n + 1);
            x.inr = 0;
            x.dw_int = word_dw(w);
            if (x.dw_int) x.f.dw = *x.dw_int;
            x.spl = true;
            x.cand = c;
            feats.push_back(std::move(x));
        }
    }

    // ------------------------------------------------ 中英混输
    std::optional<std::vector<Cand>> mixed_insert(const std::vector<Cand> & all, const std::string & input,
                                                  bool lower_only) {
        if (!(cfg.mixed && llm && llm->has_mixed() && !all.empty())) return std::nullopt;
        if (lower_only) {
            if (!(cfg.mixed_lower && lower_alpha_quote(input))) return std::nullopt;
        } else if (!has_upper(input) || !alpha_quote(input)) {
            return std::nullopt;
        }
        if (all[0].start != 0) return std::nullopt;
        const std::string context = strip_spaces(f.context_text());
        int beam = cfg.lattice_beam ? *cfg.lattice_beam : 0;
        if (beam <= 0) beam = llm->is_daemon() ? 1 : 2;
        MixedOptions opts = cfg.mixed_opts;
        opts.lower = cfg.mixed_lower;
        opts.lower_ambiguous = cfg.mixed_lower && cfg.mixed_ambiguous;
        MixedOutcome r = llm->mixed(context, input, beam, cfg.lattice_homophones, cfg.mixed_budget_ms, opts, cfg.mixed_async);
        if (!r.ok || r.paths.empty()) {
            dbg("mixed: no result " + r.why);
            return std::nullopt;
        }
        const PathScore & best = r.paths[0];
        if (best.w.empty()) return std::nullopt;
        std::string text;
        int pos;
        double margin;
        if (lower_only) {
            if (!has_alpha(best.w)) return std::nullopt;
            text = mixed_spaces(best.w);
            // 基线：词图的纯中文路径认不出 Rime 能容错的拼写（zhon），这时用实际展示的中文首选的模型分
            std::optional<double> base = r.plain;
            if (cfg.mixed_lower_base && st.rerank && st.rerank->score_input == input) {
                for (const auto & c : all) {
                    if (c.end != input.size() || has_alpha(c.text)) continue;
                    auto it = st.rerank->scores.find(c.text);
                    if (it != st.rerank->scores.end() && (!base || it->second > *base)) base = it->second;
                    break;
                }
            }
            margin = base ? best.s - *base : kInf;
            if (margin == kInf) pos = 2;
            else if (margin >= cfg.mixed_lower_first) pos = 1;
            else if (margin >= cfg.mixed_lower_show) pos = 2;
            else return std::nullopt;
        } else if (has_alpha(best.w)) {
            text = mixed_spaces(best.w);
            bool has_full_zh = false;
            for (const auto & c : all) {
                if (c.end == input.size() && !has_alpha(c.text)) { has_full_zh = true; break; }
            }
            if (!r.plain && (cfg.mixed_async || has_full_zh)) {
                // 缺少纯拼音基线分且存在覆盖全串的纯中文候选（或处于异步补刷模式）：不强行置顶，先排第 2
                margin = 0;
                pos = 2;
            } else {
                margin = r.plain ? best.s - *r.plain : kInf;
                pos = margin >= cfg.mixed_margin ? 1 : 2;
            }
        } else {
            text = best.w;
            margin = 0;
            pos = has_alpha(all[0].text) ? 1 : 2;
        }
        int found = -1;
        for (size_t i = 0; i < all.size(); i++) {
            if (all[i].text == text || all[i].text == best.w) { found = static_cast<int>(i); break; }
        }
        Cand cand;
        if (found >= 0) {
            cand = all[found];
        } else {
            std::string note;
            if (cfg.mixed_debug) {
                char b[32];
                std::snprintf(b, sizeof b, "m%.2f", margin == kInf ? 999.0 : margin);
                note = b;
            }
            // 预编辑按候选切开：拼音按音节、英文按单词（ge bi Codex xiu hao le），对不上时保持原始输入
            cand = new_cand("sentence", 0, input.size(), text, note,
                            mixed_preedit(input, text, [this](const std::string & ch) { return reverse_readings(ch); }));
        }
        std::vector<Cand> out;
        for (size_t i = 0; i < all.size(); i++) if (static_cast<int>(i) != found) out.push_back(all[i]);
        const size_t at = std::min(static_cast<size_t>(pos), out.size() + 1) - 1;
        out.insert(out.begin() + at, cand);
        char b[64];
        std::snprintf(b, sizeof b, "mixed: pos=%d margin=%.2f", pos, margin == kInf ? 999.0 : margin);
        dbg(b);
        return out;
    }

    // ------------------------------------------------ 主流程
    // 键盘误触纠错：输入是小写字母、首位候选覆盖整段时，问后端要最好的纠错整句；
    // 模型分差 / 纠错代价 >= typo_threshold（精确词图为空时直接）排到首位，否则不显示
    std::optional<std::vector<Cand>> typo_insert(const std::vector<Cand> & all, const std::string & input) {
        if (!(cfg.typo && llm && llm->has_typo() && !all.empty())) return std::nullopt;
        if ((int)input.size() < cfg.typo_min_chars) return std::nullopt;
        for (char c : input) if (c < 'a' || c > 'z') return std::nullopt;
        if (all[0].start != 0) return std::nullopt;
        // 纠错的分差只和 Suzu 词典索引切出的精确整句比。索引只认打全的音节和声母，不认 Rime 对最后一个音节的补全
        // （shiyon 读成“使用”）。首位是这样读出的整段候选时，精确池里没有它，分差比的是“是哟呢”这类凑出来的句子，
        // 纠错几乎必胜；而用户多半还没打完这个音节。这时不插纠错，交给原排序。
        // 派生拼写和模糊音（xui→xiu、diang→dian、ci→chi）读出的首位照旧判定：这类输入多是真误触。
        if (all[0].end == input.size()) {
            Cand head = all[0];   // 注释后面可能已挂上角标（◇ 等），只取［］里的读音
            if (auto a = head.comment.find("［"), b = head.comment.find("］");
                a != std::string::npos && b != std::string::npos && b > a)
                head.comment = head.comment.substr(a, b + std::string("］").size() - a);
            auto strict = reading_match(head, input, Spell::Strict);
            auto tail = strict && !*strict ? reading_match(head, input, Spell::TailPrefix) : std::nullopt;
            if (tail && *tail) {
                dbg("typo: skip, head completes the last syllable");
                return std::nullopt;
            }
        }
        const std::string context = strip_spaces(f.context_text());
        const std::string key = context + "\x01" + input;
        TypoOutcome r;
        if (st.typo_val && st.typo_key == key && st.typo_generation == llm->typo_generation()) {
            r = *st.typo_val;
        } else {
            int beam = cfg.lattice_beam ? *cfg.lattice_beam : 0;
            if (beam <= 0) beam = 2;   // F3 精确池默认宽度，两端共用同一判定阈值
            r = llm->typo(context, input, beam, cfg.typo_beam_corr, cfg.lattice_homophones, cfg.typo_budget_ms,
                          cfg.typo_keep);
            if (r.ok) {   // 超时等失败不缓存，下一次按键再试
                st.typo_generation = llm->typo_generation();
                st.typo_key = key;
                st.typo_val = r;
            }
        }
        if (!r.ok || r.text.empty() || r.cost <= 0) {
            if (!r.ok) dbg("typo: no result " + r.why);
            return std::nullopt;
        }
        const double ratio = r.margin ? *r.margin / r.cost : kInf;
        if (r.margin && ratio < cfg.typo_threshold) return std::nullopt;
        int found = -1;
        for (size_t i = 0; i < all.size(); i++) {
            if (all[i].text == r.text) { found = static_cast<int>(i); break; }
        }
        if (found == 0) return std::nullopt;
        Cand cand;
        if (found >= 0) {
            cand = all[found];
        } else {
            std::string note;
            if (cfg.typo_debug) {
                char b[32];
                std::snprintf(b, sizeof b, "t%.2f", ratio == kInf ? 999.0 : ratio);
                note = b;
            }
            cand = new_cand("sentence", 0, input.size(), r.text, note, std::nullopt);
        }
        std::vector<Cand> out;
        out.push_back(cand);
        for (size_t i = 0; i < all.size(); i++) if (static_cast<int>(i) != found) out.push_back(all[i]);
        char b[64];
        std::snprintf(b, sizeof b, "typo: ratio=%.2f", ratio == kInf ? 999.0 : ratio);
        dbg(b);
        return out;
    }

    std::vector<Cand> inner(std::vector<Cand> all) {
        std::vector<Cand> Yv;
        sh.weird.load(host.user_dir());
        if (all.size() < 2) {
            const std::string in0 = host.input();
            std::optional<std::vector<Cand>> mixed;
            if (all.size() == 1 && llm && host.get_option("ai_rerank")) mixed = mixed_insert(all, in0, false);
            if (!mixed) dbg("skip: <2 candidates");
            SUZU_EX(ex_->skip = mixed ? "lt2_mixed" : "lt2");
            return mixed ? *mixed : all;
        }
        const std::string input = host.input();
        if (!st.rerank) st.rerank = RerankState{};
        RerankState & rs = *st.rerank;
        bool shrinking;
        if (rs.skip && *rs.skip == input) {
            shrinking = true;
        } else if (!rs.last.empty() && input.size() < rs.last.size()) {
            rs.skip = input;
            shrinking = true;
        } else {
            rs.skip.reset();
            shrinking = false;
        }
        rs.last = input;
        flags.shr = shrinking ? "1" : "0";
        bool gen_probe = false;
        std::optional<std::vector<GenWord>> gen_pre;
        bool gen_pre_tried = false;
        bool use_model = llm != nullptr && host.get_option("ai_rerank");
        gen_off = opt_off("suzu_gen_off");
        SUZU_EX(ex_->shrinking = shrinking; ex_->use_model_initial = use_model; ex_->gen_off = gen_off);
        if (!lower_alpha_quote_space(input)) {
            auto mixed = use_model ? mixed_insert(all, input, false) : std::nullopt;
            SUZU_EX(ex_->skip = mixed ? "non_pinyin_mixed" : "non_pinyin");
            return mixed ? *mixed : all;
        }
        if (use_model && !llm->match_code(cfg.code_pattern, input)) {
            use_model = false;
            gen_probe = cfg.generate && !gen_off && llm->has_generate();
            SUZU_EX(ex_->code_match = false);
        }

        const std::vector<Cand> orig = all;
        std::vector<Cand> full;
        std::vector<int> full_pos;
        std::map<size_t, std::vector<int>> groups;
        for (size_t i = 0; i < orig.size(); i++) {
            if (!is_emoji_cand(orig[i])) groups[orig[i].end].push_back(static_cast<int>(i) + 1);
        }
        std::optional<size_t> best_e;
        auto git = groups.find(input.size());
        if (git != groups.end() && git->second.size() >= 2) {
            best_e = input.size();
        } else {
            for (const auto & c : orig) {
                if (c.end < input.size() && !is_emoji_cand(c) && utf8_len(c.text) == 2) {
                    auto g = groups.find(c.end);
                    if (g != groups.end() && g->second.size() >= 2) { best_e = c.end; break; }
                }
            }
        }
        if (!best_e) {
            for (auto & [e, g] : groups) if (g.size() >= 2 && (!best_e || e > *best_e)) best_e = e;
        }
        if (best_e) {
            for (int i : groups[*best_e]) { full.push_back(orig[i - 1]); full_pos.push_back(i); }
        }
        SUZU_EX(for (auto & [e, g] : groups) ex_->groups.emplace_back(e, g); ex_->best_e = best_e;
                ex_->full_pos = full_pos);
        if (full.size() < 2) {
            dbg("skip: group<2");
            SUZU_EX(ex_->skip = "group_lt2");
            return orig;
        }
        all = full;
        std::optional<JValue> & rp = flags.rp;
        if (rp) {
            rp->set("gp1", JValue::integer(full_pos[0]));
            rp->set("be", JValue::integer(static_cast<int64_t>(*best_e)));
            rp->set("n1", JValue::str(orig[0].text));
            rp->set("n1t", JValue::str(orig[0].type));
            JValue nat = JValue::array();
            flags.nat.clear();
            for (size_t i = 0; i < orig.size() && i < 20; i++) {
                JValue x = JValue::object();
                x.set("t", JValue::str(orig[i].text));
                x.set("e", JValue::integer(static_cast<int64_t>(orig[i].end)));
                x.set("ty", JValue::str(orig[i].type));
                nat.push(x);
                flags.nat.push_back({orig[i].text, static_cast<int>(orig[i].end)});
            }
            rp->set("nat", nat);
            flags.has_nat = true;
            JValue c = JValue::object();
            c.set("fb", JValue::number(cfg.freq_beta));
            c.set("pg", JValue::number(cfg.pair_gamma));
            c.set("cg", JValue::number(cfg.corr_gamma));
            c.set("fp", JValue::number(cfg.fuzzy_penalty));
            c.set("gm", JValue::number(cfg.gate_margin));
            c.set("gms", JValue::number(cfg.gate_margin_short));
            c.set("ew", JValue::number(cfg.expected_length_weight));
            rp->set("cfg", c);
        }
        std::vector<Cand> out;
        std::optional<Cand> extra_first, extra_second;
        auto finish = [&]() {
            std::vector<Cand> res;
            if (rp) {
                rp->set("cat", JValue::integer(out.size() != full_pos.size() ? 2 : 0));
                const Cand * x = extra_first ? &*extra_first : extra_second ? &*extra_second : nullptr;
                if (x) rp->set("s2", JValue::str(x->text));
            }
            std::unordered_set<int> isfull(full_pos.begin(), full_pos.end());
            size_t k = 0;
            for (size_t i = 0; i < orig.size(); i++) {
                if (isfull.count(static_cast<int>(i) + 1)) {
                    k++;
                    if (k <= out.size()) res.push_back(out[k - 1]);
                } else {
                    res.push_back(orig[i]);
                }
            }
            for (size_t j = k; j < out.size(); j++) res.push_back(out[j]);
            if (extra_first) {
                Yv.push_back(*extra_first);
                for (auto & c : res) if (c.text != extra_first->text) Yv.push_back(c);
            } else if (extra_second && !res.empty()) {
                Yv.push_back(res[0]);
                Yv.push_back(*extra_second);
                for (size_t i = 1; i < res.size(); i++) if (res[i].text != extra_second->text) Yv.push_back(res[i]);
            } else {
                for (auto & c : res) Yv.push_back(c);
            }
        };

        const std::string context = strip_spaces(f.context_text());
        if (rp) rp->set("c", JValue::str(tail_chars(context, 30)));
        const int kmax = cand_limit(!all.empty() && all[0].type == "sentence");
        std::vector<std::string> cands;
        for (size_t i = 0; i < all.size() && static_cast<int>(i) < kmax; i++) cands.push_back(all[i].text);

        std::string key1 = context + "\x01";
        for (size_t i = 0; i < cands.size(); i++) { if (i) key1 += "\x02"; key1 += cands[i]; }
        const bool s1_hit = sh.filter_cache && sh.filter_cache->key == key1 && !sh.filter_cache->result.empty();
        const bool merged = llm != nullptr && llm->has_score_gen() && !s1_hit;
        const bool wants_gen = cfg.generate && !gen_off && best_e && *best_e == input.size() && llm != nullptr &&
                               llm->has_generate();
        std::optional<ScoreGenOutcome> sg;
        const auto ts = std::chrono::steady_clock::now();
        const long long ts0 = tos();
        if (gen_probe && *best_e == input.size()) {
            if (merged) {
                ScoreGenOutcome r = llm->score_gen(context, cands, input, cfg.gen_k, true);
                if (r.gen_ok) { gen_pre = r.gen; gen_pre_tried = true; use_model = true; sg = r; }
            } else {
                GenOutcome g = llm->generate(context, input, cfg.gen_k, false);
                if (g.ok) { gen_pre = g.words; gen_pre_tried = true; use_model = true; }
            }
        }
        bool ok = false;
        std::vector<std::string> result;
        std::optional<std::unordered_map<std::string, double>> scores;
        if (!use_model) {
            flags.s1 = "off";
        } else if (s1_hit) {
            ok = true;
            result = sh.filter_cache->result;
            scores = sh.filter_cache->scores;
            flags.s1 = "hit";
        } else {
            sh.infer_n++;
            ScoreOutcome r;
            if (sg) {
                r = sg->score;
            } else if (merged && wants_gen) {
                ScoreGenOutcome x = llm->score_gen(context, cands, input, cfg.gen_k, false);
                r = x.score;
                gen_pre_tried = x.gen_why != "not_tried" || x.gen_ok;
                if (x.gen_ok) gen_pre = x.gen; else gen_pre.reset();
            } else {
                r = llm->score(context, cands, false);
            }
            if (r.ok) {
                ok = true;
                result = r.rank;
                const int k = static_cast<int>(result.size());
                if (k >= 2 && k < static_cast<int>(cands.size())) {
                    sh.cand_cap = k;
                    flags.s1 = "cap" + std::to_string(k);
                    char b[160];
                    std::snprintf(b, sizeof b, " max_candidates=%d 核心仅返回 %d 个候选，打分组降到 %d", kmax, k, k);
                    append_line("llm_errors.txt", now_hms("%Y-%m-%d %H:%M:%S") + b);
                    SUZU_EX(ex_->skip = "cap_k"; ex_->s1 = flags.s1);
                    return orig;
                }
                scores = get_scores(r, cands);
                FilterCache fc;
                fc.key = key1;
                fc.result = result;
                fc.scores = scores;
                sh.filter_cache = fc;
                flags.s1 = "miss";
            } else {
                flags.s1 = "skip:" + (r.why.empty() ? std::string("nil") : r.why);
                if (r.why == "unprepared") llm->prepare(context);
            }
        }
        {
            char b[160];
            std::snprintf(b, sizeof b, "scored: ok=%s ctx_len=%zu cands=%zu input_len=%zu", ok ? "true" : "false",
                          context.size(), cands.size(), input.size());
            dbg(b);
        }

        // === 统一排序：总分 = 名次先验 + λ·模型分 + 个人习惯 ===
        const int n = static_cast<int>(cands.size());
        const bool has_model = ok && scores.has_value();
        std::unordered_map<std::string, int> mrank;
        if (has_model) for (size_t i = 0; i < result.size(); i++) mrank.emplace(result[i], static_cast<int>(i) + 1);
        static const std::unordered_map<std::string, double> kEmpty;
        std::vector<RFeat> feats = replay_cands(all, full_pos, n, mrank, has_model ? *scores : kEmpty, input,
                                                sh.pairs.prev());
        const UnifiedParams p = personal_params(cfg.uni);
        const int hn = std::min(han_count(context), 30);
        const int cc = unified_chars(all.empty() ? "" : all[0].text);
        const double lam = unified_lam(p, hn, static_cast<int>(input.size()), has_model, cc);
        pmark("sg", ts, ts0, has_model, static_cast<int>(cands.size()));
        const size_t pn0 = feats.size();
        auto skip_tail = add_generated(feats, all, n, has_model, best_e, input, context, rp, gen_pre, gen_pre_tried);
        const size_t pn1 = feats.size();
        add_lattice(feats, all, n, has_model, best_e, cc, input, context, skip_tail);
        const size_t pn2 = feats.size();
        if (auto an = stick_anchor(input)) {
            add_spliced(feats, all, n, has_model, input, context, an->first, an->second);
            for (auto & x : feats) if (x.t.compare(0, an->first.size(), an->first) == 0) x.f.stk = true;
        }
        rs.score_input = input;
        rs.scores.clear();
        for (const auto & x : feats) if (x.f.s) rs.scores[x.t] = *x.f.s;
        std::vector<Feat> fv;
        for (size_t i = 0; i < feats.size(); i++) { fv.push_back(feats[i].f); fv.back().id = static_cast<int>(i); }
        std::vector<int> sorted = unified_order(fv, p, lam).idx;
        const int base_top = lam > 0 ? unified_order(fv, p, 0).idx[0] : sorted[0];
        flags.mtop = feats[sorted[0]].o ? *feats[sorted[0]].o : -1;
#if SUZU_RANK_EXPLAIN
        if (RankExplain * ex_ = rank_explain_sink()) {
            ex_->kmax = kmax; ex_->n = n; ex_->s1 = flags.s1; ex_->has_model = has_model;
            if (has_model) ex_->model_rank = result;
            ex_->cfg_uni = cfg.uni; ex_->p = p;
            ex_->sw_recent_off = opt_off("suzu_recent_off"); ex_->sw_pairs_off = opt_off("suzu_pairs_off");
            ex_->sw_corr_off = opt_off("suzu_corr_off");
            ex_->hints_valid = st.rank_hints.valid; ex_->hints_input_match = st.rank_hints.input == input;
            ex_->hn = hn; ex_->cc = cc; ex_->input_len = static_cast<int>(input.size()); ex_->ctx_empty = context.empty();
            ex_->lam = lam;
            // 重新调用同一个 unified_order 取总分（生产代码只留了下标）；顺序必须与 sorted 相同
            const Ordered o = unified_order(fv, p, lam);
            const Ordered o0 = unified_order(fv, p, 0);
            ex_->order_lam = o.idx;
            ex_->order_base = o0.idx;
            ex_->order_recheck_ok = o.idx == sorted && base_top == (lam > 0 ? o0.idx[0] : sorted[0]);
            ex_->smax = o.smax; ex_->smax0 = o0.smax;
            ex_->base_top = base_top;
            const bool hv = st.rank_hints.valid && st.rank_hints.input == input;
            for (size_t i = 0; i < feats.size(); i++) {
                const RFeat & x = feats[i];
                ExplainFeat e;
                e.text = x.t; e.type = x.ty; e.src = x.cand.src; e.start = x.cand.start; e.end = x.cand.end;
                e.kind = i < pn0 ? (x.gen ? "b" : "n") : i < pn1 ? "g" : i < pn2 ? "l" : "s";
                e.o = x.o; e.mr = x.mr; e.gr = x.gr; e.inr = x.inr; e.dw = x.dw_int; e.q = x.q; e.f = x.f;
                e.gen = x.gen; e.spl = x.spl;
                if (hv) { auto it = st.rank_hints.ro.find(x.t); if (it != st.rank_hints.ro.end()) e.ro = it->second; }
                const double t1 = unified_score(fv[i], p, lam, o.smax, &e.terms);
                const double t0 = unified_score(fv[i], p, 0, o0.smax, &e.terms0);
                for (size_t k = 0; k < o.idx.size(); k++) if (o.idx[k] == static_cast<int>(i)) e.total = o.total[k];
                for (size_t k = 0; k < o0.idx.size(); k++) if (o0.idx[k] == static_cast<int>(i)) e.total0 = o0.total[k];
                // 分项来自 unified_score，总分来自 unified_order：两者须逐位相等（同一函数同一输入）
                if (!(t1 == e.total || (std::isinf(t1) && std::isinf(e.total)))) ex_->total_recheck_ok = false;
                if (!(t0 == e.total0 || (std::isinf(t0) && std::isinf(e.total0)))) ex_->total_recheck_ok = false;
                ex_->feats.push_back(std::move(e));
            }
        }
#endif
        if (unified_gate_top(sorted, base_top, fv, p, lam, unified_gate_for(p, hn, cc), SUZU_EX_GATE_PTR)) flags.gated = 1;
        SUZU_EX(ex_->order_gated = sorted);
        if (rp) {
            JValue g = JValue::array();
            for (auto & x : feats) g.push(feat_json(x));
            rp->set("g", g);
            rp->set("uni", JValue::integer(1));
            rp->set("lam", JValue::number(lam));
            rp->set("ucfg", params_json(p));
            rp->set("hn", JValue::integer(hn));
            rp->set("cc", JValue::integer(cc));
        }

        // 第二阶段：拼出的句子与 Rime 的整句比分，胜了置顶，否则放第二位
        const Cand & o1 = orig[0];
        const bool o1_full = o1.end == input.size() && !is_emoji_cand(o1) && !weird(o1.text);
        // 观察点：把下面 if 的条件逐项记下（同一组表达式，只读）
        SUZU_EX(auto & s2_ = ex_->stage2; s2_.considered = true; s2_.c_model = has_model; s2_.c_lam = lam > 0;
                s2_.c_prefix = *best_e < input.size(); s2_.c_ctx = !context.empty();
                s2_.c_o1 = !(o1_full && o1.type != "sentence"); s2_.c_english = !english_input(orig, input);
                s2_.c_cfg = cfg.stage2; s2_.c_opt = host.get_option("ai_stage2"); s2_.c_shrink = !shrinking;
                s2_.c_rest = static_cast<int>(input.size() - *best_e) >= cfg.stage2_min_rest; s2_.placement = "none");
        if (has_model && lam > 0 && *best_e < input.size() && !context.empty() &&
            !(o1_full && o1.type != "sentence") && !english_input(orig, input) && cfg.stage2 &&
            host.get_option("ai_stage2") && !shrinking &&
            static_cast<int>(input.size() - *best_e) >= cfg.stage2_min_rest) {
            const std::string w1 = feats[sorted[0]].t;
            const std::string rest = input.substr(*best_e);
            SUZU_EX(ex_->stage2.entered = true; ex_->stage2.w1 = w1);
            auto & fc = sh.filter_cache;
            std::optional<std::string> w2;
            if (fc && fc->s2 && fc->s2->w1 == w1 && fc->s2->rest == rest) {
                w2 = fc->s2->w2;
                flags.s2 = "hit";
                SUZU_EX(ex_->stage2.cache_hit = true);
            } else {
                flags.s2 = "run";
                w2 = second_stage(context, w1, rest);
                if (fc) fc->s2 = FilterCache::S2{w1, rest, w2};
            }
            SUZU_EX(ex_->stage2.have_w2 = w2.has_value(); ex_->stage2.same_as_o1 = w2 && o1.text == w1 + *w2);
            if (w2 && o1.text != w1 + *w2) {
                const std::string x = w1 + *w2;
                bool win = true;
                std::optional<double> s_n, s_x;
                if (o1_full && o1.type == "sentence") {
                    win = false;
                    if (utf8_len(o1.text) == utf8_len(x)) {
                        const std::string key = o1.text + "\x01" + x;
                        if (fc && fc->s2c && fc->s2c->key == key) {
                            s_n = fc->s2c->n;
                            s_x = fc->s2c->x;
                        } else {
                            ScoreOutcome r = llm->score(context, {o1.text, x}, false);
                            if (r.ok) {
                                auto sc2 = get_scores(r, {o1.text, x});
                                if (sc2 && valid_score(sc2->at(o1.text)) && valid_score(sc2->at(x))) {
                                    s_n = sc2->at(o1.text);
                                    s_x = sc2->at(x);
                                    if (fc) fc->s2c = FilterCache::S2c{key, s_n, s_x};
                                }
                            }
                        }
                        win = unified_stage2_wins(p, lam, s_n, s_x);
                    }
                }
                Cand cand = new_cand("sentence", o1.start, input.size(), x, cfg.badge2, full_preedit(orig, input, &x));
                if (win) extra_first = cand; else extra_second = cand;
                SUZU_EX(auto & s2_ = ex_->stage2; s2_.cmp = o1_full && o1.type == "sentence"; s2_.s_n = s_n; s2_.s_x = s_x;
                        s2_.win = win; s2_.placement = win ? "first" : "second"; s2_.text = x);
                if (rp) {
                    rp->set("s2w1", JValue::str(w1));
                    rp->set("s2win", JValue::integer(win ? 1 : 0));
                    if (s_n) rp->set("s2n", JValue::number(*s_n));
                    if (s_x) rp->set("s2x", JValue::number(*s_x));
                    rp->set("s2cmp", JValue::integer(o1_full && o1.type == "sentence" ? 1 : 0));
                }
            }
        }

        for (size_t i = 0; i < sorted.size(); i++) {
            const RFeat & x = feats[sorted[i]];
            Cand c = x.cand;
            std::string b;
            if (i == 0 && !pinned_head && !cfg.badge.empty() && ((lam > 0 && x.f.s) || sorted[i] != base_top)) {
                b = (sorted[i] == base_top && cfg.badge_dim) ? cfg.badge + "\xEF\xB8\x8E" : cfg.badge;
            }
            if (!b.empty()) {
                SUZU_EX(ex_->badge_on = c.text);
                c.comment = c.comment.empty() ? b : c.comment + " " + b;
                if (c.src >= 0) c.shadow = true;
            }
            out.push_back(c);
        }
        for (int i = n + 1; i <= static_cast<int>(all.size()); i++) if (!skip_tail.count(i)) out.push_back(all[i - 1]);
        SUZU_EX(ex_step(ex_, "group_ranked", out));
        finish();
        // 不用模型时的首位：原首位不是整段候选时保持原样，否则是 λ=0 统一排序的首位（与 ◇ 的判定一致）
        const bool lead_full = std::find(full_pos.begin(), full_pos.end(), 1) != full_pos.end();
        flags.bt = !lead_full && !orig.empty() ? orig[0].text : feats[base_top].t;
        SUZU_EX(ex_->bt = flags.bt; ex_step(ex_, "merged", Yv));
        if (cfg.debug_latency && !Yv.empty()) {
            // 候选池：哈希加来源（n 原生、b 原生且被生成、g 生成、l 词图、s 拼接）
            std::string pool;
            for (size_t i = 0; i < feats.size(); i++) {
                const char src = i < pn0 ? (feats[i].gen ? 'b' : 'n') : i < pn1 ? 'g' : i < pn2 ? 'l' : 's';
                pool += (pool.empty() ? "" : ",") + fnv8(feats[i].t) + src;
            }
            char tt[48];
            std::snprintf(tt, sizeof tt, " tot=%.1f lam=%.2f", ms_since(t_start), lam);
            dbg("top in=" + input + " bt=" + fnv8(flags.bt) + " ft=" + fnv8(Yv[0].text) + tt + flags.prof + " pool=" + pool);
        }
        return Yv;
    }
};

// ---------------------------------------------------------------- 外层

RerankFilter::RerankFilter(SessionHost & host, SessionState & st, AiBackend * ai) : host_(host), st_(st), ai_(ai) {}

void RerankFilter::reset_configs() {
    configs().clear();
    shared().overrides.reset();
}

const FilterConfig & RerankFilter::config() {
    Shared & sh = shared();
    const std::string sid = host_.schema_id();
    const std::string ud = host_.user_dir();
    const uint64_t ver = sh.overrides.refresh(ud);
    auto & m = configs();
    auto it = m.find(sid);
    if (it == m.end() || it->second.overrides_ver != ver || it->second.user_dir != ud) {
        const bool was_cached = (it != m.end());
        OverlayConfigReader overlay(host_.config(), sh.overrides.snapshot());
        CachedFilterConfig next{FilterConfig::load(overlay), ver, ud};
        if (was_cached) {
            it->second = std::move(next);
            sh.filter_cache.reset();
        } else {
            it = m.emplace(sid, std::move(next)).first;
        }
    }
    cfg_ = &it->second.cfg;
    if (cfg_->dict && *cfg_->dict != sh.reverse_dict) sh.reverse_dict = *cfg_->dict;
    return *cfg_;
}

std::string RerankFilter::context_text() { return session_context(host_, st_, ai_); }

bool RerankFilter::is_fuzzy(const Cand & c, const std::string & input) {
    Impl im(*this, config());
    return config().fuzzy_penalty > 0 && im.fuzzy_raw(c, input);
}

std::vector<Cand> RerankFilter::begin(const std::function<std::optional<Cand>()> & pull) {
    const FilterConfig & cfg = config();
    Shared & sh = shared();
    const bool diag_stuck = st_.in_filter;
    sh.glyph.set_user_dir(host_.user_dir());
    sh.glyph.refresh();
    tail_glyph_ = sh.glyph.count() > 0;
    Impl im(*this, cfg);
    if (sh.select_stats_on || (ai_ && ai_->has_fix_note())) im.flags.rp = JValue::object();
    SUZU_EX(*ex_ = RankExplain{}; ex_->input = host_.input());

    std::vector<Cand> native;
    while (static_cast<int>(native.size()) < cfg.scan_limit) {
        auto c = pull();
        if (!c) break;
        if (tail_glyph_ && sh.glyph.bad(c->text)) { SUZU_EX(ex_->glyph_dropped++); continue; }
        native.push_back(std::move(*c));
    }
    SUZU_EX(ex_step(ex_, "native", native));

    // 超时补刷：前端切换内部选项 _suzu_refresh 触发按原输入重算，这一轮模型请求只给很短的时限
    const bool rv = host_.get_option("_suzu_refresh");
    const bool refreshing = st_.refresh_opt.has_value() && *st_.refresh_opt != rv;
    st_.refresh_opt = rv;
    std::optional<double> saved_budget;
    FilterConfig * mcfg = const_cast<FilterConfig *>(&cfg);
    const int saved_lat = cfg.lattice_budget_ms;
    if (refreshing && ai_) {
        saved_budget = ai_->budget_ms();
        ai_->set_budget_ms(10);
        mcfg->lattice_budget_ms = 10;
    } else if (cfg.score_budget_ms > 0 && ai_) {
        saved_budget = ai_->budget_ms();
        ai_->set_budget_ms(cfg.score_budget_ms);
    }
    const std::optional<long long> to0 = ai_ ? std::optional<long long>(ai_->timeouts()) : std::nullopt;

    // 置顶候选（pin_cand_filter）是用户明确的指定：按置顶顺序固定在最前面，只重排其后的候选
    size_t np = 0;
    while (np < native.size() && native[np].pinned) np++;
    const std::vector<Cand> pinned(native.begin(), native.begin() + static_cast<std::ptrdiff_t>(np));
    // 候选映射（emoji_defer_filter 按用户的 emoji_custom.txt 插入）也是用户写明的位置：
    // 不参与打分，排完后放回原处——拼音键的跟在首选后，词键的跟在对应的词后
    std::vector<MappedCand> mapped;
    std::vector<Cand> body;
    for (size_t i = np; i < native.size(); i++) {
        const Cand & c = native[i];
        const bool head = c.type == "emoji_custom_head";
        if (head || c.type == "emoji_custom") {
            mapped.push_back({c, body.empty() ? std::string() : body.back().text, head});
        } else {
            body.push_back(c);
        }
    }
    im.pinned_head = np > 0;
    SUZU_EX(ex_->np = static_cast<int>(np); for (auto & m : mapped) ex_->mapped.push_back(ex_item(m.c));
            ex_step(ex_, "body", body));

    st_.in_filter = true;
    bool ok = true;
    std::vector<Cand> cap;
    try {
        cap = im.inner(body);
    } catch (const std::exception & e) {
        ok = false;
        if (cfg.debug_latency) im.append_line("llm_errors.txt", now_hms("%H:%M:%S") + " " + e.what());
    }
    st_.in_filter = false;

    if (saved_budget) {
        ai_->set_budget_ms(*saved_budget);
        mcfg->lattice_budget_ms = saved_lat;
    }
    const std::optional<long long> to1 = ai_ ? std::optional<long long>(ai_->timeouts()) : std::nullopt;
    host_.set_property("_suzu_stale", (to0 && to1 && *to1 > *to0) ? "1" : "");
    SUZU_EX(ex_->ok = ok; ex_step(ex_, "rerank_out", cap));
    if (!ok || cap.empty()) { cap = body; SUZU_EX(ex_step(ex_, "fallback_body", cap)); }
    auto post_head = SelectInfo::PostHead::Unchanged;
    if (ok && cfg.mixed_lower && ai_ && host_.get_option("ai_rerank")) {
        const std::string inp = host_.input();
        if (inp.size() >= 3 && lower_alpha_quote(inp)) {
            if (auto m = im.mixed_insert(cap, inp, true)) {
                if (!m->empty() && !cap.empty() && m->front().text != cap.front().text)
                    post_head = SelectInfo::PostHead::Mixed;
                cap = *m;
                SUZU_EX(ex_->mixed_lower_applied = true; ex_step(ex_, "mixed_lower", cap));
            }
        }
    }
    if (!cfg.typo && ai_ && ai_->is_daemon()) {
        st_.typo_val.reset();
        ai_->release_typo();
    } else if (ok && cfg.typo && ai_ && host_.get_option("ai_rerank")) {
        if (auto m = im.typo_insert(cap, host_.input())) {
            post_head = SelectInfo::PostHead::Typo;
            cap = *m;
            SUZU_EX(ex_->typo_applied = true; ex_step(ex_, "typo", cap));
        }
    }
    if (np > 0) {
        // 生成或拼出的候选可能与置顶词同文字：留置顶的那个
        std::unordered_set<std::string> seen;
        for (const auto & c : pinned) seen.insert(c.text);
        std::vector<Cand> merged = pinned;
        SUZU_EX(for (auto & c : cap) if (!(c.src >= 0 || !seen.count(c.text))) ex_->pin_dedup_dropped++);
        for (auto & c : cap) if (c.src >= 0 || !seen.count(c.text)) merged.push_back(std::move(c));
        cap = std::move(merged);
        SUZU_EX(ex_step(ex_, "pin_restore", cap));
    }
    if (!mapped.empty()) { cap = place_mapped(std::move(cap), mapped); SUZU_EX(ex_step(ex_, "mapped", cap)); }
    input_now_ = host_.input();
    long_seen_ = 0;
    {
        std::vector<Cand> kept;
        for (auto & c : cap) if (keep_tail_long(c)) kept.push_back(c);
        SUZU_EX(ex_->long_dropped = static_cast<int>(cap.size() - kept.size()));
        cap = std::move(kept);
    }
    if (tail_glyph_) {
        std::vector<Cand> kept;
        for (auto & c : cap) if (!sh.glyph.bad(c.text)) kept.push_back(c);
        SUZU_EX(ex_->glyph_tail_dropped = static_cast<int>(cap.size() - kept.size()));
        cap = std::move(kept);
    }
    SUZU_EX(ex_step(ex_, "final", cap));

    // 选词信息：每个候选在原始顺序和最终顺序里的位次（整段上屏时补全选词记录要用）
    {
        auto info = std::make_shared<SelectInfo>();
        info->input = host_.input();
        for (size_t i = 0; i < native.size(); i++) info->o.emplace(native[i].text, static_cast<int>(i) + 1);
        for (size_t i = 0; i < cap.size(); i++) {
            if (info->f.emplace(cap[i].text, static_cast<int>(i) + 1).second) info->f_order.push_back(cap[i].text);
        }
        info->n = static_cast<int>(native.size());
        info->s1 = im.flags.s1.empty() ? "-" : im.flags.s1;
        info->s2 = im.flags.s2.empty() ? "-" : im.flags.s2;
        info->ft = cap.empty() ? "" : cap[0].text;
        info->post_head = post_head;
        info->of = native.empty() ? "" : native[0].text;
        info->mg = im.flags.mg;
        info->gated = im.flags.gated;
        info->mtop = im.flags.mtop;
        info->bt = im.flags.bt;
        if (ok && im.flags.rp) {
            // 还原置顶和映射后再标记，避免回放用文字猜测同名候选的来源。
            if (np || !mapped.empty())
                im.flags.rp->set("pinned", JValue::integer(!cap.empty() && cap.front().pinned ? 1 : 0));
            info->rp = im.flags.rp;
            info->nat = im.flags.nat;
            info->has_nat = im.flags.has_nat;
        }
        info->t = now_sec();
        info->prev = sh.pairs.prev();
        st_.select_info = info;
    }

    // 候选异常诊断（只记数字与候选类型）
    {
        const std::string input = host_.input();
        std::map<std::string, int> types;
        for (auto & c : native) types[c.type.empty() ? "?" : c.type]++;
        std::string parts;
        for (auto & [ty, k] : types) parts += (parts.empty() ? "" : ",") + ty + ":" + std::to_string(k);
        char b[512];
        std::snprintf(b, sizeof b, "%s len=%zu native=%zu(%s) cap=%zu ok=%d stuck=%d exhausted=%d",
                      now_hms("%H:%M:%S").c_str(), input.size(), native.size(), parts.c_str(), cap.size(), ok ? 1 : 0,
                      diag_stuck ? 1 : 0, static_cast<int>(native.size()) < cfg.scan_limit ? 1 : 0);
        const std::string rec = b;
        sh.diag_ring[sh.diag_next] = rec;
        sh.diag_next = (sh.diag_next + 1) % 16;
        bool plain = input.size() >= 2 && input.size() <= 12;
        if (plain) {
            const char c0 = input[0];
            plain = c0 >= 'a' && c0 <= 'z' && c0 != 'i' && c0 != 'u' && c0 != 'v';
            for (size_t i = 1; plain && i < input.size(); i++) plain = (input[i] >= 'a' && input[i] <= 'z') || input[i] == '\'';
        }
        if (plain) {
            const char * why = nullptr;
            if (diag_stuck) why = "stuck";
            else if (native.size() < 3) why = "native";
            else if (cap.size() < 3 && cap.size() < native.size()) why = "cap";
            const int64_t now = now_sec();
            if (why && sh.diag_dumps < 200 && now - sh.diag_last >= 30 && !host_.user_dir().empty()) {
                sh.diag_last = now;
                sh.diag_dumps++;
                std::string text = "=== " + now_hms("%m-%d %H:%M:%S") + " lua anomaly=" + why + " " + rec + "\n";
                text += "recent filter calls (oldest first): time input_len native(types) cap ok stuck exhausted\n";
                for (int i = 0; i < 16; i++) {
                    const std::string & r = sh.diag_ring[(sh.diag_next + i) % 16];
                    if (!r.empty()) text += "  " + r + "\n";
                }
                append_text(host_.user_dir() + "/suzu_diag.txt", text);
            }
        }
    }

    // 记下这一键的首选，下一键做前缀稳定性
    if (st_.rerank) {
        RerankState & rs = *st_.rerank;
        if (!(rs.top && rs.top->input == input_now_)) rs.prev = rs.top;
        if (!cap.empty()) rs.top = RerankState::Top{input_now_, cap[0].text, cap[0].end == input_now_.size()};
        else rs.top.reset();
    }
    return cap;
}

bool RerankFilter::keep_tail_long(const Cand & c) {
    const FilterConfig & cfg = *cfg_;
    if (cfg.long_sentence_keep <= 0) return true;
    if (!(c.type == "sentence" && c.end == input_now_.size() && std::max(0, utf8_len(c.text)) >= cfg.long_sentence_chars))
        return true;
    long_seen_++;
    return long_seen_ <= cfg.long_sentence_keep;
}

bool RerankFilter::keep_tail(const Cand & c) {
    if (tail_glyph_ && shared().glyph.bad(c.text)) return false;
    return keep_tail_long(c);
}

}  // namespace suzu::logic
