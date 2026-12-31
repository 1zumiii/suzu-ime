// 英文词与拼音词一起排序：转译分、常用程度、个人加分与让位
#include "test_util.h"

#include <map>
#include <memory>

#include "fakes.h"
#include "logic/latin_word.h"
#include "logic/rerank_filter.h"
#include "logic/shared.h"
#include "logic/yield_top.h"

using namespace suzu::logic;

namespace {

struct Ai : t::FakeBackend {
    std::map<std::string, double> s;
    std::map<std::string, std::vector<std::pair<std::string, double>>> words;
    Ai() {
        score_of = [this](const std::string & t) -> std::optional<double> {
            const auto it = s.find(t);
            return it == s.end() ? std::nullopt : std::optional<double>(it->second);
        };
    }
    std::vector<std::pair<std::string, double>> meanings(const std::string & w) override { return words[w]; }
};

Cand cand(const std::string & text, size_t end, double base, bool latin = false, double own = 0) {
    Cand c;
    c.text = text;
    c.end = end;
    c.type = latin ? "table" : "phrase";
    c.base = BaseScore{base, 0, own};
    c.latin = latin;
    return c;
}

std::vector<Cand> rank(Ai & ai, const std::string & input, std::vector<Cand> cands, const char * context = "今天天气不错") {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-latin-word";
    host.sid = "latin_word";
    host.cfg.v["translator/dictionary"] = "suzu";
    host.in = input;
    host.opts["ai_rerank"] = true;
    shared().filter_cache.reset();
    shared().cand_cap.reset();
    auto st = std::make_unique<SessionState>();
    if (*context) st->history = {context};
    for (size_t i = 0; i < cands.size(); i++) cands[i].src = static_cast<int>(i);
    RerankFilter filter(host, *st, &ai);
    size_t k = 0;
    auto out = filter.begin([&]() -> std::optional<Cand> { return k < cands.size() ? std::optional<Cand>(cands[k++]) : std::nullopt; });
    return out;
}

}  // namespace

TCASE("latin_word_score") {
    Ai ai;
    ai.words["bug"] = {{"错误", -3.3}, {"漏洞", -1.1}};
    ai.s = {{"错误", -5}, {"漏洞", -6}};
    const UnifiedParams p;
    CHECK(std::abs(*latin_word_score(ai, "这个", "bug", p) - -7.1) < 1e-9);   // 取加上常用程度之后最高的
    CHECK(std::abs(*latin_word_score(ai, "这个", "BUG", p) - -7.1) < 1e-9);
    CHECK(*latin_word_score(ai, "这个", "won", p) == p.lu);                   // 没收录意思
    ai.fail_why = "timeout";
    CHECK(!latin_word_score(ai, "这个", "bug", p));
}

TCASE("latin_word_rank") {
    // 意思一样通顺时，看平时会不会夹在中文里打
    Ai ai;
    ai.s = {{"也是", -8}, {"也说", -12}, {"是", -5}, {"漏洞", -5}, {"的", -9}};
    ai.words["yes"] = {{"是", -7.7}};
    ai.words["bug"] = {{"漏洞", -1.1}};
    const auto yes = rank(ai, "yes", {cand("yes", 3, -5, true), cand("也是", 3, -6), cand("也说", 3, -8)});
    CHECK(yes.size() == 3 && yes[0].text == "也是" && yes[1].text != "");
    ai.s["不过"] = -8;
    ai.s["不够"] = -12;
    const auto bug = rank(ai, "bug", {cand("不过", 3, -7), cand("不够", 3, -8), cand("bug", 3, -10, true)});
    CHECK(bug.size() == 3 && bug[0].text == "bug" && bug[0].comment.find("◇") != std::string::npos);
    // 自己常打的，常用程度的扣分由个人加分补回来
    const auto own = rank(ai, "yes", {cand("也是", 3, -6), cand("也说", 3, -8), cand("yes", 3, -5, true, 7)});
    CHECK(own.size() == 3 && own[0].text == "yes");
    // 只有一个拼音词时同样比
    const auto one = rank(ai, "yes", {cand("yes", 3, -5, true), cand("也是", 3, -6)});
    CHECK(one.size() == 2 && one[0].text == "也是");
    // 没有整段的拼音词：不动
    const auto alone = rank(ai, "yes", {cand("yes", 3, -5, true), cand("也", 2, -6)});
    CHECK(!alone.empty() && alone[0].text == "yes");
    // 上文不足：按基础分
    ai.fail_why = "no_context";
    const auto none = rank(ai, "yes", {cand("也是", 3, -6), cand("yes", 3, -10, true)}, "");
    CHECK(none.size() == 2 && none[0].text == "也是");
}

TCASE("latin_word_typo") {
    // 正好打完的英文词排第一时不算打错；候选为空也不出错
    Ai ai;
    ai.s = {{"李哥", -9}, {"直播", -5}, {"的", -9}, {"猎", -9}, {"烈", -9}};
    ai.words["live"] = {{"直播", -1}};
    TypoOutcome typo;
    typo.ok = true;
    typo.text = "李哥";
    typo.cost = 1;
    typo.margin = typo.head_margin = 50;
    ai.typo_r = typo;
    const auto r = rank(ai, "live", {cand("live", 4, -5, true), cand("猎", 4, -26), cand("烈", 4, -27)});
    CHECK(!r.empty() && r[0].text == "live");
    CHECK(rank(ai, "live", {}).empty());
}

TCASE("unknown_slots") {
    Ai ai;
    ai.s = {{"没傻", -18}, {"没沙", -4}};
    auto r = rank(ai, "meisha", {cand("没傻", 6, -2), cand("没啥", 6, -15), cand("没沙", 6, -8)});
    CHECK(r.size() == 3 && r[0].text == "没沙" && r[1].text == "没啥" && r[2].text == "没傻");
    ai.s["没傻"] = -5;
    r = rank(ai, "meisha", {cand("没傻", 6, -2), cand("没啥", 6, -15), cand("没沙", 6, -8)});
    CHECK(r.size() == 3 && r[0].text == "没傻" && r[1].text == "没啥" && r[2].text == "没沙");
    ai.s.clear();
    r = rank(ai, "meisha", {cand("没啥", 6, -15), cand("没沙", 6, -8)});
    CHECK(r.size() == 2 && r[0].text == "没啥" && r[1].text == "没沙");
}

TCASE("latin_word_gate") {
    // 门控只管中文之间，英文留在原来的名次
    std::vector<Feat> f(3);
    f[0].s = -5; f[1].s = -4.5; f[2].s = -4;
    std::vector<int> order = {2, 1, 0};
    CHECK(gate_beside_latin(order, {0, 1, 2}, {false, false, true}, f, UnifiedParams{}, 1, 2.5));
    CHECK((order == std::vector<int>{2, 0, 1}));
}

TCASE("latin_word_yield") {
    // 中英之间有模型分时不比历史总次数；没有模型分照旧
    shared().pairs.reset_all();
    shared().pairs.init((t::fresh_dir("latin_yield") / "recent_pairs.tsv").string());
    for (int i = 0; i < 40; i++) shared().pairs.record_selection(std::nullopt, "bug", "不过", 2, "bug");
    const auto top = [&](std::optional<double> en, double zh) {
        SessionState st;
        if (en) {
            st.rerank.emplace();
            st.rerank->score_input = "bug";
            st.rerank->score_lam = 1;
            st.rerank->scores = {{"bug", *en}, {"不过", zh}};
        }
        std::vector<Cand> c = {cand("bug", 3, 0, true), cand("不过", 3, 0)};
        yield_top(c, "bug", "◇", st, true);
        return c[0].text;
    };
    CHECK(top(-4.8, -11.4) == "bug");
    CHECK(top(-7.0, -7.0) == "不过");
    CHECK(top(std::nullopt, 0) == "不过");
    shared().pairs.reset_all();
}

TCASE("badge_latin") {
    std::vector<Cand> c = {cand("开户 ill", 8, 0), cand("开回来了", 8, 0)};
    c[0].src = 0;
    c[1].comment = "◇";
    badge_latin(c, "◇");
    CHECK(c[0].comment == "◇" && c[0].shadow && c[1].comment.empty());
}
