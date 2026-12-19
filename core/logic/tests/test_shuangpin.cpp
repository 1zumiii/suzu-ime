// 双拼映射：映射表与 Python 参考实现（按 Rime 拼写运算语义逐条执行上游规则）的结果逐条一致，切分与还原的边界情况
#include <cstdint>

#include "fakes.h"
#include "test_util.h"

#include "logic/shuangpin.h"

using namespace suzu::logic;
using namespace suzu::logic::shuangpin;

namespace {
uint64_t fnv(const std::string & s) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : s) { h ^= c; h *= 0x100000001b3ULL; }
    return h;
}
std::string full(const char * id, const char * raw) {
    auto r = Scheme::get(id)->to_full(raw);
    return r ? *r : std::string("(none)");
}
}  // namespace

TCASE("shuangpin_tables_match_reference") {
    // 期望值由参考脚本生成：对同一音节表执行 rime-suzu 2adcb1e^ 上游方案的 speller/algebra，
    // 只取两键编码，同码多音时罕用读法（lo、nue）排后，逐行 "code=音节,音节;\n" 拼接后取 FNV-1a 64
    struct Want { const char * id; size_t n; uint64_t h; };
    const Want want[] = {
        {"flypy", 424, 0x43e1adea43341bf6ULL},   {"natural", 424, 0x605951b45be2361aULL},
        {"mspy", 435, 0x4ba7e6e9b7118e0fULL},    {"sogou", 429, 0xf8cc5f6da9045003ULL},
        {"abc", 414, 0xcf78bf5449be5c49ULL},     {"ziguang", 418, 0x77fd8c627a94b8e2ULL},
        {"jiajia", 429, 0x04b3fcd11869f16eULL},
    };
    CHECK(syllables().size() == 416);
    for (const auto & w : want) {
        const Scheme * s = Scheme::get(w.id);
        CHECK(s != nullptr);
        if (!s) continue;
        std::string dump;
        for (const auto & e : s->entries()) {
            dump += e.code + "=";
            for (size_t i = 0; i < e.sylls.size(); i++) dump += (i ? "," : "") + e.sylls[i];
            dump += ";\n";
        }
        CHECK(s->code_count() == w.n);
        CHECK(fnv(dump) == w.h);
    }
    CHECK(Scheme::get("quanpin") == nullptr);
    CHECK(Scheme::get("mspy")->uses_semicolon());
    CHECK(Scheme::get("ziguang")->uses_semicolon());
    CHECK(!Scheme::get("flypy")->uses_semicolon());
}

TCASE("shuangpin_to_full") {
    CHECK(full("flypy", "nihc") == "ni'hao");
    CHECK(full("flypy", "vsgo") == "zhong'guo");
    CHECK(full("flypy", "uuru") == "shu'ru");
    CHECK(full("natural", "nihk") == "ni'hao");
    CHECK(full("mspy", "x;") == "xing");
    CHECK(full("sogou", "x;") == "xing");
    // 零声母
    CHECK(full("flypy", "aa") == "a");
    CHECK(full("flypy", "ah") == "ang");
    CHECK(full("mspy", "oa") == "a");
    // 同码多音取常用读法
    CHECK(full("flypy", "lo") == "luo");
    CHECK(full("flypy", "nt") == "nve");
    const auto * lo = Scheme::get("flypy")->lookup("lo");
    CHECK(lo && lo->size() == 2 && (*lo)[1] == "lo");
    // 末尾落单键只确定声母；隔音符前同样
    CHECK(full("flypy", "nihcv") == "ni'hao'zh");
    CHECK(full("flypy", "u") == "sh");
    CHECK(full("flypy", "a") == "a");
    CHECK(full("flypy", "ni'hc") == "ni'hao");
    CHECK(full("flypy", "n'ih") == "n'chang");
    // 推不出前缀、非法组合、大写与非方案按键都不映射
    CHECK(full("mspy", "o") == "(none)");
    CHECK(full("flypy", "x;") == "(none)");
    CHECK(full("flypy", "Ni") == "(none)");
    CHECK(full("flypy", "") == "(none)");
    CHECK(full("flypy", "'") == "(none)");
}

TCASE("shuangpin_split_offsets") {
    auto u = Scheme::get("flypy")->split("ni'hcv");
    CHECK(u && u->size() == 3);
    if (u && u->size() == 3) {
        CHECK((*u)[0].start == 0 && (*u)[0].end == 2 && (*u)[0].sylls.front() == "ni");
        CHECK((*u)[1].start == 3 && (*u)[1].end == 5 && (*u)[1].sylls.front() == "hao");
        CHECK((*u)[2].partial() && (*u)[2].prefix == "zh" && (*u)[2].start == 5);
    }
}

TCASE("shuangpin_active_scheme") {
    t::FakeConfig c;
    CHECK(active_scheme("rime_ice", c).empty());
    CHECK(active_scheme("double_pinyin", c) == "natural");
    CHECK(active_scheme("double_pinyin_flypy", c) == "flypy");
    CHECK(active_scheme("double_pinyin_xyz", c).empty());
    CHECK(active_scheme("double_pinyinx", c).empty());
    c.lists[kCompiledKey] = {"mspy"};
    CHECK(active_scheme("rime_ice", c) == "mspy");
    CHECK(active_scheme("suzu", c) == "mspy");
    c.lists[kCompiledKey] = {"bogus"};
    CHECK(active_scheme("suzu", c).empty());
    // 标量（运行时覆盖层会热加载的那种）不算：只有部署后编译进方案的列表才生效
    c.lists.erase(kCompiledKey);
    c.v[kCompiledKey] = "flypy";
    CHECK(active_scheme("rime_ice", c).empty());
}

// ---------------------------------------------------------------- 重排过滤器在双拼下的行为
#include <memory>

#include "logic/rerank_filter.h"
#include "logic/shared.h"

namespace {
Cand sp_cand(const std::string & text, size_t end, const std::string & reading = "", const char * type = "sentence") {
    Cand c;
    c.text = text;
    c.start = 0;
    c.end = end;
    c.type = type;
    if (!reading.empty()) c.comment = "［" + reading + "］";
    return c;
}

struct SpRun {
    std::vector<std::string> out;
    std::vector<std::string> gen_inputs, lat_inputs;
    int scores = 0, typo_calls = 0;
};

// scheme 为空时是全拼
SpRun sp_run(const char * scheme, const std::string & input, const std::vector<Cand> & native,
             std::function<void(t::FakeBackend &)> setup) {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-shuangpin";
    host.cfg.v["translator/dictionary"] = "suzu";
    host.sid = std::string("sp_") + (scheme ? scheme : "full");
    if (scheme) host.cfg.lists[kCompiledKey] = {scheme};
    host.in = input;
    host.opts["ai_rerank"] = true;
    t::FakeBackend ai;
    ai.score_of = [](const std::string &) -> std::optional<double> { return -10.0; };
    if (setup) setup(ai);
    shared().filter_cache.reset();
    shared().cand_cap.reset();
    auto st = std::make_unique<SessionState>();
    st->history = {"今天天气不错"};
    std::vector<Cand> cands = native;
    for (size_t i = 0; i < cands.size(); i++) cands[i].src = static_cast<int>(i);
    RerankFilter filter(host, *st, &ai);
    size_t j = 0;
    auto head = filter.begin([&]() -> std::optional<Cand> {
        if (j >= cands.size()) return std::nullopt;
        return cands[j++];
    });
    SpRun r;
    for (auto & c : head) r.out.push_back(c.text);
    r.gen_inputs = ai.gen_inputs;
    r.lat_inputs = ai.lat_inputs;
    r.scores = ai.scores_called;
    r.typo_calls = ai.typo_calls;
    return r;
}

bool sp_has(const std::vector<std::string> & v, const std::string & s) {
    for (auto & x : v) if (x == s) return true;
    return false;
}
}  // namespace

TCASE("shuangpin_filter_generate_uses_full_pinyin") {
    // 小鹤 nihcv：生成收到还原后的 ni'hao'zh；字数和音节数（3）对不上的生成词不进候选
    const std::vector<Cand> native = {sp_cand("你好这", 5), sp_cand("你好真", 5)};
    auto r = sp_run("flypy", "nihcv", native, [](t::FakeBackend & ai) {
        ai.gen = std::vector<GenWord>{{"你好中", -1.0, 1}, {"你好", -1.5, 2}, {"你好周到", -2.0, 3}};
    });
    CHECK(!r.gen_inputs.empty() && r.gen_inputs.back() == "ni'hao'zh");
    CHECK(sp_has(r.out, "你好中"));
    CHECK(!sp_has(r.out, "你好"));
    CHECK(!sp_has(r.out, "你好周到"));
    // 还原不出（微软双拼落单的 o 推不出声母）：不生成，照常打分
    auto bad = sp_run("mspy", "x;o", {sp_cand("行哦", 3), sp_cand("星哦", 3)}, [](t::FakeBackend & ai) {
        ai.gen = std::vector<GenWord>{{"兴", -1.0, 1}};
    });
    CHECK(bad.gen_inputs.empty());
    CHECK(bad.scores > 0);
}

TCASE("shuangpin_filter_lattice_and_semicolon") {
    // 词图收到全拼；分号是微软双拼的 ing（y; = ying），不当成非拼音输入
    const std::vector<Cand> native = {sp_cand("应该如何是好", 12), sp_cand("应该如何适好", 12)};
    auto lat = [](t::FakeBackend & ai) {
        ai.lat = std::vector<PathScore>{{"应该入户是好", -2.0}, {"应该如何是好啊", -1.0}};
        ai.score_of = [](const std::string & w) -> std::optional<double> { return w == "应该入户是好" ? -1.0 : -10.0; };
    };
    auto r = sp_run("mspy", "y;glruheuihk", native, lat);
    auto ref = sp_run(nullptr, "yinggairuheshihao", {sp_cand("应该如何是好", 17), sp_cand("应该如何适好", 17)}, lat);
    CHECK(sp_has(ref.out, "应该入户是好"));
    CHECK(r.scores > 0);
    CHECK(!r.lat_inputs.empty() && r.lat_inputs.back() == "ying'gai'ru'he'shi'hao");
    CHECK(sp_has(r.out, "应该入户是好"));
    CHECK(!sp_has(r.out, "应该如何是好啊"));
    // 全拼方案遇到分号仍按非拼音输入跳过模型
    auto full = sp_run(nullptr, "y;glruheuihk", native, nullptr);
    CHECK(full.scores == 0);
}

TCASE("shuangpin_filter_no_typo") {
    TypoOutcome t;
    t.ok = true;
    t.text = "输入法";
    t.cost = 2;
    t.margin = 6.0;
    const std::vector<Cand> native = {sp_cand("水如酒", 6), sp_cand("睡入酒", 6)};
    auto sp = sp_run("flypy", "uvrujq", native, [&](t::FakeBackend & ai) { ai.typo_r = t; });
    CHECK(sp.typo_calls == 0);
    CHECK(!sp.out.empty() && sp.out[0] != "输入法");
}

TCASE("shuangpin_filter_fuzzy") {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-shuangpin";
    host.sid = "sp_fuzzy";
    host.cfg.lists[kCompiledKey] = {"flypy"};
    auto st = std::make_unique<SessionState>();
    t::FakeBackend ai;
    RerankFilter filter(host, *st, &ai);
    CHECK(!filter.is_fuzzy(sp_cand("你好", 4, "nǐ hǎo", "phrase"), "nihc"));
    CHECK(filter.is_fuzzy(sp_cand("李好", 4, "lǐ hǎo", "phrase"), "nihc"));
    // 落单键按前缀：nihcv 的 v 是 zh
    CHECK(!filter.is_fuzzy(sp_cand("你好中", 5, "nǐ hǎo zhōng", "phrase"), "nihcv"));
    CHECK(filter.is_fuzzy(sp_cand("你好吃", 5, "nǐ hǎo chī", "phrase"), "nihcv"));
    // lo 码两读：luo、lo 都不算模糊；nt 是 nve（读音里写作 nue）
    CHECK(!filter.is_fuzzy(sp_cand("落", 2, "luò", "phrase"), "lo"));
    CHECK(!filter.is_fuzzy(sp_cand("咯", 2, "lo", "phrase"), "lo"));
    CHECK(!filter.is_fuzzy(sp_cand("虐", 2, "nüè", "phrase"), "nt"));
}
