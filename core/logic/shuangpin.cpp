#include "logic/shuangpin.h"

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>

#include "logic/host.h"
#include "logic/spelling_rules.h"
#include "logic/t9.h"
#include "logic/utf8.h"

namespace suzu::logic::shuangpin {

namespace {

// 白霜词库（cn_dicts_frost）出现的全部音节（去掉了词库错误 junding），另补 zhei、fiao、nun 三个规范读音。
// 没有 m、n、ng、hm：雾凇方案本来就把它们擦掉
constexpr const char * kSyllables =
    "a ai an ang ao ba bai ban bang bao bei ben beng bi bian biang biao bie bin bing bo bu ca cai can "
    "cang cao ce cei cen ceng cha chai chan chang chao che chen cheng chi chong chou chu chua chuai "
    "chuan chuang chui chun chuo ci cong cou cu cuan cui cun cuo da dai dan dang dao de dei den deng "
    "di dia dian diao die ding diu dong dou du duan dui dun duo e ei en eng er fa fan fang fei fen "
    "feng fiao fo fou fu ga gai gan gang gao ge gei gen geng gong gou gu gua guai guan guang gui gun "
    "guo ha hai han hang hao he hei hen heng hong hou hu hua huai huan huang hui hun huo ji jia jian "
    "jiang jiao jie jin jing jiong jiu ju juan jue jun ka kai kan kang kao ke kei ken keng kong kou ku "
    "kua kuai kuan kuang kui kun kuo la lai lan lang lao le lei leng li lia lian liang liao lie lin "
    "ling liu lo long lou lu luan lun luo lv lve ma mai man mang mao me mei men meng mi mian miao mie "
    "min ming miu mo mou mu na nai nan nang nao ne nei nen neng ni nian niang niao nie nin ning niu "
    "nong nou nu nuan nue nun nuo nv nve o ou pa pai pan pang pao pei pen peng pi pian piao pie pin "
    "ping po pou pu qi qia qian qiang qiao qie qin qing qiong qiu qu quan que qun ran rang rao re ren "
    "reng ri rong rou ru rua ruan rui run ruo sa sai san sang sao se sen seng sha shai shan shang shao "
    "she shei shen sheng shi shou shu shua shuai shuan shuang shui shun shuo si song sou su suan sui "
    "sun suo ta tai tan tang tao te tei teng ti tian tiao tie ting tong tou tu tuan tui tun tuo wa wai "
    "wan wang wei wen weng wo wu xi xia xian xiang xiao xie xin xing xiong xiu xu xuan xue xun ya yan "
    "yang yao ye yi yin ying yo yong you yu yuan yue yun za zai zan zang zao ze zei zen zeng zha zhai "
    "zhan zhang zhao zhe zhei zhen zheng zhi zhong zhou zhu zhua zhuai zhuan zhuang zhui zhun zhuo zi "
    "zong zou zu zuan zui zun zuo";

// 同一编码对应多个音节时，罕用读法排后面：lo（咯）让给 luo，nue 让给 nve（雾凇显示为 nve）
bool rare(const std::string & s) { return s == "lo" || s == "nue" || s == "lue"; }

}  // namespace

const std::vector<std::string> & syllables() {
    static const std::vector<std::string> s = [] {
        std::vector<std::string> out;
        std::string cur;
        for (const char * p = kSyllables;; p++) {
            if (*p == ' ' || *p == 0) {
                if (!cur.empty()) out.push_back(cur);
                cur.clear();
                if (*p == 0) break;
            } else {
                cur += *p;
            }
        }
        return out;
    }();
    return s;
}

std::vector<std::pair<std::string, std::vector<std::string>>> apply_algebra(const char * const * rules, size_t n,
                                                                            const std::vector<std::string> & sylls) {
    // 认不出的规则跳过：映射只用于模型功能，宁可少映射也不出错
    std::vector<std::pair<std::string, std::vector<std::string>>> out;
    for (const auto & [sp, from] : spelling::compile({rules, rules + n}, sylls, false)) {
        std::vector<std::string> names;
        for (const auto & f : from) names.push_back(sylls[f.syllable]);
        out.emplace_back(sp, std::move(names));
    }
    return out;
}

Scheme::Scheme(const SchemeDef & d) : def_(d) {
    semicolon_ = std::string_view(d.alphabet).find(';') != std::string_view::npos;
    for (auto & [code, names] : apply_algebra(d.algebra, d.algebra_n, syllables())) {
        if (code.size() != 2 || !is_key(code[0]) || !is_key(code[1])) continue;   // 一键码（如 o）和词库错误不进表
        std::stable_sort(names.begin(), names.end(),
                         [](const std::string & a, const std::string & b) { return !rare(a) && rare(b); });
        codes_.push_back({code, std::move(names)});
    }
    std::sort(codes_.begin(), codes_.end(), [](const Entry & a, const Entry & b) { return a.code < b.code; });
    // 一键前缀：以该键开头的全部编码所对应音节的最长公共前缀
    for (int c = 0; c < 128; c++) {
        if (!is_key(static_cast<char>(c))) continue;
        std::optional<std::string> lcp;
        for (const auto & e : codes_) {
            if (e.code[0] != c) continue;
            for (const auto & s : e.sylls) {
                if (!lcp) { lcp = s; continue; }
                size_t k = 0;
                while (k < lcp->size() && k < s.size() && (*lcp)[k] == s[k]) k++;
                lcp->resize(k);
            }
        }
        if (lcp) prefix_[c] = *lcp;
    }
}

const Scheme * Scheme::get(std::string_view id) {
    static std::mutex mu;
    static std::map<std::string, std::unique_ptr<Scheme>, std::less<>> cache;
    const SchemeDef * d = scheme_by_id(id);
    if (!d) return nullptr;
    std::lock_guard<std::mutex> lk(mu);
    auto it = cache.find(id);
    if (it == cache.end()) it = cache.emplace(std::string(id), std::make_unique<Scheme>(*d)).first;
    return it->second.get();
}

const std::vector<std::string> * Scheme::lookup(std::string_view code) const {
    auto it = std::lower_bound(codes_.begin(), codes_.end(), code,
                               [](const Entry & e, std::string_view c) { return e.code < c; });
    if (it == codes_.end() || it->code != code) return nullptr;
    return &it->sylls;
}

const std::string & Scheme::key_prefix(char c) const {
    static const std::string empty;
    const unsigned char u = static_cast<unsigned char>(c);
    return u < 128 ? prefix_[u] : empty;
}

std::optional<std::vector<Unit>> Scheme::split(std::string_view raw) const {
    std::vector<Unit> out;
    size_t i = 0;
    while (i < raw.size()) {
        const char c = raw[i];
        if (c == '\'') { i++; continue; }
        if (!is_key(c)) return std::nullopt;
        const bool has_next = i + 1 < raw.size() && is_key(raw[i + 1]);
        if (has_next) {
            const auto * s = lookup(raw.substr(i, 2));
            if (!s) return std::nullopt;
            out.push_back({i, i + 2, *s, {}});
            i += 2;
            continue;
        }
        // 落单的一键：只出现在末尾或隔音符前
        const std::string & p = key_prefix(c);
        if (p.empty()) return std::nullopt;
        out.push_back({i, i + 1, {}, p});
        i += 1;
    }
    if (out.empty()) return std::nullopt;
    return out;
}

std::optional<std::string> Scheme::to_full(std::string_view raw) const {
    auto units = split(raw);
    if (!units) return std::nullopt;
    std::string out;
    for (const auto & u : *units) {
        if (!out.empty()) out += '\'';
        out += u.partial() ? u.prefix : u.sylls.front();
    }
    return out;
}

std::string active_scheme(const std::string & schema_id, const ConfigReader & compiled) {
    for (const auto & v : compiled.get_list(kCompiledKey))
        if (scheme_by_id(v)) return v;
    // 用户自己挂的上游方案：double_pinyin 是自然码，其余按后缀
    constexpr std::string_view kPrefix = "double_pinyin";
    if (schema_id.rfind(kPrefix, 0) != 0) return {};
    std::string_view rest = std::string_view(schema_id).substr(kPrefix.size());
    if (rest.empty()) return "natural";
    if (rest.front() != '_') return {};
    rest.remove_prefix(1);
    return scheme_by_id(rest) ? std::string(rest) : std::string();
}

InputView::InputView(const std::string & schema_id, const ConfigReader & compiled, std::string_view input)
    : t9_(t9::active(compiled)) {
    if (t9_) return;   // 九键与双拼的设置互斥（设置补丁只写一种），万一同时出现，以九键为准
    sp_ = Scheme::get(active_scheme(schema_id, compiled));
    if (!sp_) return;
    auto units = sp_->split(input);
    if (!units) return;
    units_ = units->size();
    full_ = sp_->to_full(input);
}

bool InputView::fits(std::string_view w) const { return !sp_ || utf8_len(w) == static_cast<int>(units_); }

bool InputView::keys(std::string_view s) const {
    if (t9_) return t9::keys(s);
    for (char c : s) if (!(sp_->is_key(c) || c == '\'' || c == ' ')) return false;
    return !s.empty();
}

std::string InputView::code_input(const std::string & input) const {
    std::string s = input;
    if (sp_) std::replace(s.begin(), s.end(), ';', 'z');
    // 九键的数字按字母计：code_pattern（如 [a-z]{2,}）照常按键数判断
    if (t9_)
        for (auto & c : s)
            if (t9::is_digit_key(c)) c = 'a';
    return s;
}

bool InputView::fuzzy(size_t start, size_t end, std::string_view input,
                      const std::vector<std::vector<std::string>> & sy) const {
    const size_t a = std::min(start, input.size());
    const size_t b = end > start ? std::min(end, input.size()) : input.size();
    if (t9_) return !t9::matches(input.substr(a, b - a), sy);
    auto units = sp_->split(input.substr(a, b - a));
    if (!units || units->size() != sy.size()) return false;
    auto norm = [](std::string s) {   // 读音里的 v 已换成 u
        std::replace(s.begin(), s.end(), 'v', 'u');
        return s;
    };
    for (size_t i = 0; i < sy.size(); i++) {
        const Unit & u = (*units)[i];
        bool hit = false;
        for (const auto & opt : sy[i]) {
            if (u.partial()) hit = hit || opt.rfind(norm(u.prefix), 0) == 0;
            else
                for (const auto & s : u.sylls) hit = hit || norm(s) == opt;
        }
        if (!hit) return true;
    }
    return false;
}

}  // namespace suzu::logic::shuangpin
