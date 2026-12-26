// 让位：首选连续被改掉后，常改选的词排到它前面；撤回、重启、整理后仍一致
#include "test_util.h"

#include <map>
#include <memory>

#include "fakes.h"
#include "logic/files.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"
#include "logic/shared.h"
#include "logic/yield_memory.h"

using namespace suzu::logic;

namespace {
size_t count_lines(const t::fs::path & p) {
    std::vector<std::string> l;
    return read_lines(p.string(), l) ? l.size() : 0;
}
bool yields(const YieldMemory & m, const std::string & top, std::optional<double> diff = std::nullopt) {
    const auto r = m.rival("dianzi", top);
    return r && should_yield(*r, diff);
}
}  // namespace

TCASE("yield_memory") {
    const auto file = t::fresh_dir("yield") / "recent_yields.tsv";
    YieldMemory m;
    m.init(file.string());
    int64_t t = 1700000000;
    const auto pick = [&](const char * w, const char * top = "电子") { return m.record("dianzi", top, w, t += 60); };
    CHECK(!m.rival("dianzi", "电子"));
    CHECK(pick("点子"));
    CHECK(!yields(m, "电子", 0.0));                    // 改一次不算
    pick("点子");
    pick("点子");
    CHECK(yields(m, "电子", 0.0));
    CHECK(!yields(m, "电子", -12.0));                  // 模型很肯定时，几次改选还不够
    CHECK(!yields(m, "点子", 0.0));                    // 反过来没有理由

    // 撤回：内存与文件都回到之前
    m.revert(*pick("点子"));
    CHECK_EQ(m.rival("dianzi", "电子")->rejects, 3);
    CHECK_EQ(count_lines(file), 3u);

    // 要了一次原来的首选：连续次数清零，不再让位，次数还在
    const auto top = pick("电子");
    CHECK_EQ(m.rival("dianzi", "电子")->rejects, 0);
    CHECK_EQ(m.rival("dianzi", "电子")->count, 3.0);
    CHECK(!yields(m, "电子", 0.0));
    m.revert(*top);                                    // 误选后又删掉，连续次数也回来
    CHECK_EQ(m.rival("dianzi", "电子")->rejects, 3);

    YieldMemory again;
    again.init(file.string());
    CHECK(yields(again, "电子", 0.0));

    // 不记：含控制字符、非拼音、没有汉字的
    CHECK(!pick("点\t子") && !m.record("Dianzi", "电子", "点子", t) && !pick("😀") && !m.record("", "电子", "点子", t));

    // 记录多了整理成次数，判断不变
    for (int i = 0; i < 5100; i++) m.record("shi", "是", i % 2 ? "事" : "是", t += 60);
    const auto before = m.rival("shi", "是");
    again.init(file.string());
    CHECK(count_lines(file) < 20);
    again.init(file.string());
    CHECK(yields(again, "电子", 0.0));
    CHECK(before && again.rival("shi", "是")->count == before->count && again.rival("shi", "是")->top_count == before->top_count);
}

TCASE("yield_revert_interleaved") {
    // 撤回之前别的会话又记过这串拼音：只退这一次，与重新读文件的结果相同
    const auto file = t::fresh_dir("yield_mixed") / "recent_yields.tsv";
    YieldMemory m;
    m.init(file.string());
    int64_t t = 1700000000;
    const auto pick = [&](const char * w) { return *m.record("dianzi", "电子", w, t += 60); };
    const auto check = [&](double count, double top, int rejects) {
        YieldMemory again;
        again.init(file.string());
        for (const auto & r : {m.rival("dianzi", "电子"), again.rival("dianzi", "电子")})
            CHECK(r && r->count == count && r->top_count == top && r->rejects == rejects);
    };
    pick("点子");
    pick("点子");
    const auto mistake = pick("电子");
    pick("点子");
    m.revert(mistake);                                 // 误选的首选没有发生过，连续改选接得上
    check(3, 0, 3);
    const auto wrong = pick("点子");
    pick("点子");
    m.revert(wrong);
    check(4, 0, 4);
}

TCASE("yield_rerank") {
    // 从过滤器到选词的整条路径：记的始终是引擎原来的首选
    const auto d = t::fresh_dir("yield_rerank");
    t::FakeHost host;
    host.ud = d.string();
    host.cfg.v["translator/dictionary"] = "suzu";
    host.cfg.v["llm_rerank/badge"] = "◇";
    host.sid = "yield_rerank";
    host.opts["ai_rerank"] = true;
    t::FakeBackend ai;
    const std::map<std::string, double> scores = {{"电子", -2}, {"点子", -3}, {"垫子", -6}};
    ai.score_of = [&](const std::string & s) -> std::optional<double> {
        const auto it = scores.find(s);
        return it == scores.end() ? std::nullopt : std::optional<double>(it->second);
    };
    RerankProcessor::reset_globals();
    shared().pairs.reset_all();
    shared().filter_cache.reset();
    shared().cand_cap.reset();
    SessionState st;
    st.history = {"昨天就让他们把"};
    RerankProcessor p(host, st, &ai);
    p.init();
    bool pin = false;
    const auto show = [&] {
        host.in = "dianzi";
        RerankFilter filter(host, st, &ai);
        size_t k = 0;
        const char * w[] = {"电子", "点子", "垫子"};
        return filter.begin([&]() -> std::optional<Cand> {
            if (k >= 3) return std::nullopt;
            Cand c;
            c.text = w[k];
            c.type = "phrase";
            c.end = 6;
            c.pinned = pin && k == 0;
            c.src = static_cast<int>(k++);
            return c;
        });
    };
    const auto choose = [&](const std::string & w) {
        const auto v = show();
        SelectQuery q;
        q.input = "dianzi";
        for (size_t i = 0; i < v.size(); i++) if (v[i].text == w) { q.cand = v[i]; q.selected_index = static_cast<int>(i); }
        p.on_select(q);
    };
    CHECK_EQ(show()[0].text, std::string("电子"));
    choose("点子");
    CHECK_EQ(show()[0].text, std::string("电子"));
    for (int i = 0; i < 3; i++) choose("点子");
    auto v = show();
    CHECK(v[0].text == "点子" && v[1].text == "电子" && v[2].text == "垫子");
    CHECK(v[0].comment.empty() && v[1].comment.empty());
    CHECK_EQ(st.select_info->raw_top, std::string("电子"));
    choose("点子");                                    // 让位之后要首位的，仍算改掉了引擎的首选
    CHECK_EQ(shared().pairs.rival("dianzi", "电子")->rejects, 5);

    host.set_option("suzu_corr_off", true);           // 关掉选词记忆：不让位也不记
    CHECK_EQ(show()[0].text, std::string("电子"));
    choose("垫子");
    host.set_option("suzu_corr_off", false);
    CHECK_EQ(shared().pairs.rival("dianzi", "电子")->rejects, 5);
    pin = true;                                        // 置顶是用户写明的
    CHECK_EQ(show()[0].text, std::string("电子"));
    pin = false;

    p.take_learned();
    choose("电子");                                    // 要回原来的词，立刻恢复
    CHECK_EQ(show()[0].text, std::string("电子"));
    p.revise(p.take_learned());                       // 宿主没收下这次上屏：当没选过
    CHECK_EQ(show()[0].text, std::string("点子"));
    shared().pairs.reset_all();
}
