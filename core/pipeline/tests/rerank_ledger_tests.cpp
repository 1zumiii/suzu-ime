// 候选会话与 AI 重排的边界：拉给重排的候选换上拉取序号，重排结果换回菜单下标、来源与原文字。
#include <map>
#include <memory>
#include <optional>

#include "harness.h"
#include "logic/rerank_filter.h"
#include "logic/shared.h"
#include "pipeline/rerank_ledger.h"

using namespace suzu::pipeline;
using suzu::logic::Cand;

namespace {

Item rime(const std::string & text, int menu, bool pinned = false) {
    Item it = t::item(text);
    it.cand.src = menu;
    it.cand.start = 0;
    it.cand.end = 6;
    it.cand.pinned = pinned;
    return it;
}

Item derived(const std::string & text, int menu, const std::string & genuine, const std::string & type = "phrase") {
    Item it = rime(text, menu);
    it.cand.type = type;
    it.origin = Origin::Derived;
    it.genuine = genuine;
    return it;
}

std::string texts(const std::vector<Entry> & v) {
    std::string s;
    for (const auto & e : v) s += (s.empty() ? "" : ",") + e.cand.text;
    return s;
}

std::string menus(const std::vector<Entry> & v) {
    std::string s;
    for (const auto & e : v) s += (s.empty() ? "" : ",") + std::to_string(e.menu_index);
    return s;
}

// 与 logic/tests/test_pin_rerank.cpp 相同的假会话：模型把“校医”排在“小翼”前面
std::vector<Entry> rerank(std::vector<Item> upstream, RerankLedger & ledger) {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-rerank-ledger";
    host.cfg.v["translator/dictionary"] = "suzu";
    host.cfg.v["llm_rerank/badge"] = "◇";
    host.sid = "rerank_ledger";
    host.in = "xiaoyi";
    host.opts["ai_rerank"] = true;
    t::FakeBackend ai;
    const std::map<std::string, double> scores = {{"小翼", -12}, {"校医", -2}, {"小姨", -3}, {"效益", -5}};
    ai.score_of = [&](const std::string & s) -> std::optional<double> {
        auto it = scores.find(s);
        if (it == scores.end()) return std::nullopt;
        return it->second;
    };
    suzu::logic::shared().filter_cache.reset();
    suzu::logic::shared().cand_cap.reset();
    auto st = std::make_unique<suzu::logic::SessionState>();
    st->history = {"昨天就让他们把"};
    suzu::logic::RerankFilter filter(host, *st, &ai);
    ledger.clear();
    size_t k = 0;
    const auto head = filter.begin([&]() -> std::optional<Cand> {
        if (k >= upstream.size()) return std::nullopt;
        return ledger.record(std::move(upstream[k++]));
    });
    return ledger.resolve(head);
}

}  // namespace

TCASE("ledger record and resolve") {
    RerankLedger l;
    const Cand a = l.record(rime("甲", 4));
    const Cand b = l.record(derived("乙", 7, "己"));
    CHECK_EQ(a.src, 0);
    CHECK_EQ(b.src, 1);
    CHECK_EQ(l.size(), static_cast<size_t>(2));

    // 重排换了次序、给乙换了注释、生成了一个新候选；未标 shadow 的注释改动不带回
    Cand rb = b;
    rb.shadow = true;
    rb.comment = "新注释";
    Cand ra = a;
    ra.comment = "不该带回";
    Cand gen;
    gen.text = "丙";
    gen.src = -1;
    Cand stray;   // 序号越界的也当生成的候选
    stray.text = "丁";
    stray.src = 9;
    const auto out = l.resolve({rb, gen, ra, stray});
    CHECK_EQ(texts(out), std::string("乙,丙,甲,丁"));
    CHECK_EQ(menus(out), std::string("7,-1,4,-1"));
    CHECK(out[0].origin == Origin::Derived);
    CHECK_EQ(out[0].genuine, std::string("己"));
    CHECK_EQ(out[0].cand.comment, std::string("新注释"));
    CHECK_EQ(out[0].cand.src, 7);
    CHECK(out[1].origin == Origin::Suzu);
    CHECK_EQ(out[1].cand.src, -1);
    CHECK(out[2].origin == Origin::Rime);
    CHECK_EQ(out[2].cand.comment, std::string(""));
    CHECK_EQ(out[2].cand.src, 4);
    CHECK(out[3].origin == Origin::Suzu);
    CHECK_EQ(out[3].cand.src, -1);
}

TCASE("ledger passthrough and clear") {
    RerankLedger l;
    l.record(rime("甲", 2));
    l.record(derived("乙", 5, "己"));
    const auto & p = l.passthrough();
    CHECK_EQ(texts(p), std::string("甲,乙"));
    CHECK_EQ(menus(p), std::string("2,5"));
    CHECK_EQ(p[0].cand.src, 2);
    CHECK_EQ(p[1].genuine, std::string("己"));
    l.clear();
    CHECK_EQ(l.size(), static_cast<size_t>(0));
    CHECK_EQ(l.record(rime("丙", 0)).src, 0);
}

TCASE("ledger with rerank filter") {
    RerankLedger l;
    // 没有置顶：重排挪动次序，每个候选仍带着自己的菜单下标
    auto plain = rerank({rime("小翼", 0), rime("校医", 1), rime("小姨", 2), rime("效益", 3)}, l);
    CHECK(!plain.empty() && plain[0].cand.text == "校医" && plain[0].menu_index == 1);
    for (const auto & e : plain) {
        const std::map<std::string, int> want = {{"小翼", 0}, {"校医", 1}, {"小姨", 2}, {"效益", 3}};
        auto it = want.find(e.cand.text);
        CHECK(it != want.end() && it->second == e.menu_index && e.cand.src == e.menu_index);
    }

    // 置顶词固定在首位，换回下标后仍选得到 Rime 菜单里的那一项
    auto pinned = rerank({rime("小翼", 3, true), rime("校医", 0), rime("小姨", 1), rime("效益", 2)}, l);
    CHECK_EQ(texts(pinned), std::string("小翼,校医,小姨,效益"));
    CHECK_EQ(menus(pinned), std::string("3,0,1,2"));

    // 候选映射（词键 效益→📈）由派生候选带着原文字：跟着“效益”，来源与原文字不丢
    auto mapped = rerank({rime("小翼", 0), rime("效益", 1), derived("📈", 1, "效益", "emoji_custom"), rime("校医", 2),
                          rime("小姨", 3)},
                         l);
    size_t at = mapped.size();
    for (size_t i = 0; i < mapped.size(); i++) if (mapped[i].cand.text == "效益") at = i;
    CHECK(at + 1 < mapped.size());
    if (at + 1 < mapped.size()) {
        const Entry & e = mapped[at + 1];
        CHECK_EQ(e.cand.text, std::string("📈"));
        CHECK(e.origin == Origin::Derived);
        CHECK_EQ(e.genuine, std::string("效益"));
        CHECK_EQ(e.menu_index, 1);
    }
}
