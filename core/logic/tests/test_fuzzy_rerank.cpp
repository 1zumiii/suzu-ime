// 固定打分和最近使用，检查同一原生候选从不同入口入池时的模糊音扣分。
#include "test_util.h"

#include "fakes.h"
#include "logic/rerank_filter.h"

using namespace suzu::logic;

namespace {

std::vector<Cand> ranked(bool lattice, int limit, bool native, const std::string & input) {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-fuzzy-rerank";
    host.sid = "fuzzy_" + std::to_string(limit);
    host.cfg.v["translator/dictionary"] = "suzu";
    host.cfg.v["llm_rerank/max_candidates"] = std::to_string(limit);
    host.cfg.v["llm_rerank/lattice_min_chars"] = "2";
    host.in = input;
    host.opts["ai_rerank"] = true;
    host.reverse = {{"黄", "huang"}, {"色", "se"}};
    t::FakeBackend ai;
    ai.score_of = [](const std::string &) -> std::optional<double> { return -3.0; };
    // 过滤层直接注入补入结果，不要求真实生成器支持全拼。
    if (lattice) ai.lat = std::vector<PathScore>{{"黄色", -3.0}};
    else ai.gen = std::vector<GenWord>{{"黄色", -3.0, 1}};

    shared().filter_cache.reset();
    shared().cand_cap.reset();
    SessionState st;
    st.history = {"昨天就让他们把"};
    st.rank_hints.valid = true;
    st.rank_hints.input = input;
    st.rank_hints.rec["黄色"] = 1;
    RerankFilter filter(host, st, &ai);
    const char * words[] = {"簧舌", "荒蛇", "黄色"};
    int i = 0;
    return filter.begin([&]() -> std::optional<Cand> {
        if (i >= (native ? 3 : 2)) return std::nullopt;
        Cand c;
        c.src = i;
        c.type = "phrase";
        c.end = input.size();
        c.text = words[i++];
        c.comment = c.text == "黄色" ? "huang se" : "huang she";
        return c;
    });
}

}  // namespace

TCASE("fuzzy_recalled_native") {
    for (bool lattice : {false, true}) {
        // 原生第 3 位在上限内和靠补入时都应扣分，保留来源且不重复。
        for (int limit : {10, 2}) {
            auto fuzzy = ranked(lattice, limit, true, "huangshe");
            CHECK(fuzzy.size() == 3 && fuzzy.front().text == "簧舌" && fuzzy.back().text == "黄色" &&
                  fuzzy.back().src == 2);
        }
        auto exact = ranked(lattice, 2, true, "huangse");
        CHECK(exact.size() == 3 && exact.front().text == "黄色" && exact.front().src == 2);
        // 纯生成词仍按原规则处理，即使反查字典能给出不同读音。
        auto generated = ranked(lattice, 2, false, "huangshe");
        CHECK(generated.size() == 3 && generated.front().text == "黄色" && generated.front().src < 0);
    }
}
