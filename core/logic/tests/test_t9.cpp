// 九键拼音：拼写规则派生出的数字拼写、按键判定与读音比对，以及重排过滤器在九键下的行为
#include <memory>
#include <set>

#include "fakes.h"
#include "test_util.h"

#include "logic/rerank_filter.h"
#include "logic/shared.h"
#include "logic/shuangpin.h"
#include "logic/t9.h"

using namespace suzu::logic;

namespace {
std::map<std::string, std::vector<std::string>> t9_spellings() {
    std::map<std::string, std::vector<std::string>> m;
    for (auto & [sp, src] : shuangpin::apply_algebra(t9::kAlgebra, t9::kAlgebraN, shuangpin::syllables())) m[sp] = src;
    return m;
}
bool has(const std::vector<std::string> & v, const std::string & s) {
    for (auto & x : v) if (x == s) return true;
    return false;
}
}  // namespace

TCASE("t9_algebra_spellings") {
    const auto m = t9_spellings();
    // 每个音节都有纯数字拼写，字母拼写保留（26 键页照常打全拼）
    for (const auto & s : shuangpin::syllables()) {
        CHECK(m.count(s));
        auto it = m.find(t9::code_of(s));
        CHECK(it != m.end() && has(it->second, s));
    }
    CHECK(has(m.at("64"), "ni") && has(m.at("64"), "mi"));
    CHECK(has(m.at("426"), "hao"));
    // 超级简拼：首字母与 zh、ch、sh 也有数字版本
    CHECK(m.count("9") && has(m.at("9"), "zhong") && has(m.at("9"), "wo"));
    CHECK(m.count("94") && has(m.at("94"), "zhong") && has(m.at("94"), "xi"));
    // ü：lv、lve 与 lu、lue 同码
    CHECK(has(m.at("58"), "lv") && has(m.at("58"), "lu"));
    // 没有字母数字混杂的中间态；hm、m、n、ng 不独占
    for (const auto & [sp, src] : m) {
        bool d = false, l = false;
        for (char c : sp) (c >= '2' && c <= '9' ? d : l) = true;
        CHECK(!(d && l));
    }
    CHECK(!m.count("n4"));
    CHECK(!m.count("6i"));
}

TCASE("t9_keys_and_codes") {
    CHECK(t9::digit_of('a') == '2' && t9::digit_of('s') == '7' && t9::digit_of('v') == '8' && t9::digit_of('z') == '9');
    CHECK(t9::digit_of('1') == 0 && t9::digit_of('A') == 0);
    CHECK(t9::code_of("ni'hao") == "64426");
    CHECK(t9::code_of("ni426") == "64426");
    CHECK(t9::keys("64426"));
    CHECK(t9::keys("ni'426"));
    CHECK(t9::keys("644 26"));
    CHECK(!t9::keys("641"));
    CHECK(!t9::keys("640"));
    CHECK(!t9::keys("64;"));
    CHECK(!t9::keys("'"));
    CHECK(!t9::keys(""));
}

TCASE("t9_matches") {
    using S = std::vector<std::vector<std::string>>;
    CHECK(t9::matches("64426", S{{"ni"}, {"hao"}}));
    CHECK(t9::matches("64426", S{{"mi"}, {"hao"}}));
    CHECK(!t9::matches("64426", S{{"li"}, {"hao"}}));
    // 简拼：每字取前缀
    CHECK(t9::matches("64", S{{"ni"}, {"hao"}}));
    CHECK(t9::matches("944", S{{"zhong"}, {"guo"}}));   // zh'g
    // 拼音栏选定的字母要逐字一致：ni 不接受 mi
    CHECK(t9::matches("ni426", S{{"ni"}, {"hao"}}));
    CHECK(!t9::matches("ni426", S{{"mi"}, {"hao"}}));
    // 多音字任取一个读音；ü 读作 u
    CHECK(t9::matches("58", S{{"lu"}}));
    CHECK(t9::matches("lv", S{{"lu"}}));
    CHECK(t9::matches("24'426", S{{"chang", "zhang"}, {"hao"}}));   // 隔音符不参与比对：ch + hao
    CHECK(t9::matches("242", S{{"chang", "zhang"}}));
    CHECK(!t9::matches("", S{{"a"}}));
}

TCASE("t9_active_marker") {
    t::FakeConfig c;
    CHECK(!t9::active(c));
    c.v[t9::kCompiledKey] = "t9";   // 标量（运行时覆盖层热加载的那种）不算
    CHECK(!t9::active(c));
    c.lists[t9::kCompiledKey] = {"t9"};
    CHECK(t9::active(c));
    // 九键优先于双拼
    c.lists[shuangpin::kCompiledKey] = {"flypy"};
    shuangpin::InputView v("suzu", c, "64426");
    CHECK(static_cast<bool>(v) && v.t9() && v.restore_failed());
    CHECK(v.keys("64426") && !v.keys("nihc;"));
    CHECK(v.code_input("64426") == "aaaaa");
    CHECK(v.code_input("ni426") == "niaaa");
}

// ---------------------------------------------------------------- 重排过滤器在九键下的行为
namespace {
Cand t9_cand(const std::string & text, size_t end, const std::string & reading = "", const char * type = "sentence") {
    Cand c;
    c.text = text;
    c.start = 0;
    c.end = end;
    c.type = type;
    if (!reading.empty()) c.comment = "［" + reading + "］";
    return c;
}

struct T9Run {
    std::vector<std::string> out;
    std::vector<std::string> gen_inputs, lat_inputs;
    int scores = 0, typo_calls = 0;
};

T9Run t9_run(bool on, const std::string & input, const std::vector<Cand> & native,
             std::function<void(t::FakeBackend &)> setup) {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-t9";
    host.cfg.v["translator/dictionary"] = "suzu";
    host.sid = on ? "t9_on" : "t9_off";
    if (on) host.cfg.lists[t9::kCompiledKey] = {"t9"};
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
    T9Run r;
    for (auto & c : head) r.out.push_back(c.text);
    r.gen_inputs = ai.gen_inputs;
    r.lat_inputs = ai.lat_inputs;
    r.scores = ai.scores_called;
    r.typo_calls = ai.typo_calls;
    return r;
}
}  // namespace

TCASE("t9_filter_scores_digit_input") {
    // 九键的数字输入照常交给模型打分；还原不出唯一全拼，不做生成与整句词图
    const std::vector<Cand> native = {t9_cand("你好", 5), t9_cand("米好", 5)};
    auto setup = [](t::FakeBackend & ai) {
        ai.gen = std::vector<GenWord>{{"你好呀", -1.0, 1}};
        ai.lat = std::vector<PathScore>{{"你好", -1.0}};
        ai.score_of = [](const std::string & w) -> std::optional<double> { return w == "米好" ? -1.0 : -10.0; };
    };
    auto r = t9_run(true, "64426", native, setup);
    CHECK(r.scores > 0);
    CHECK(r.gen_inputs.empty());
    CHECK(r.lat_inputs.empty());
    CHECK(!has(r.out, "你好呀"));
    // 拼音栏选了 ni 之后（字母和数字混合）也照常打分
    auto mixed = t9_run(true, "ni426", native, setup);
    CHECK(mixed.scores > 0);
    // 没开九键的方案遇到数字仍按非拼音输入跳过模型
    auto off = t9_run(false, "64426", native, setup);
    CHECK(off.scores == 0);
}

TCASE("t9_filter_no_typo") {
    TypoOutcome t;
    t.ok = true;
    t.text = "输入法";
    t.cost = 2;
    t.margin = 6.0;
    const std::vector<Cand> native = {t9_cand("树入法", 6), t9_cand("书入法", 6)};
    auto r = t9_run(true, "748788", native, [&](t::FakeBackend & ai) { ai.typo_r = t; });
    CHECK(r.typo_calls == 0);
    CHECK(!r.out.empty() && r.out[0] != "输入法");
}

TCASE("t9_filter_fuzzy") {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-t9";
    host.sid = "t9_fuzzy";
    host.cfg.lists[t9::kCompiledKey] = {"t9"};
    auto st = std::make_unique<SessionState>();
    t::FakeBackend ai;
    RerankFilter filter(host, *st, &ai);
    CHECK(!filter.is_fuzzy(t9_cand("你好", 5, "nǐ hǎo", "phrase"), "64426"));
    CHECK(!filter.is_fuzzy(t9_cand("米好", 5, "mǐ hǎo", "phrase"), "64426"));
    CHECK(filter.is_fuzzy(t9_cand("李好", 5, "lǐ hǎo", "phrase"), "64426"));
    // 拼音栏定了 ni：mi 算模糊
    CHECK(!filter.is_fuzzy(t9_cand("你好", 5, "nǐ hǎo", "phrase"), "ni426"));
    CHECK(filter.is_fuzzy(t9_cand("米好", 5, "mǐ hǎo", "phrase"), "ni426"));
    // 简拼
    CHECK(!filter.is_fuzzy(t9_cand("中国", 2, "zhōng guó", "phrase"), "94"));
}
