// 键盘误触纠错的插入判定：模型分差 / 代价达到阈值才排到首位，否则不显示
#include "test_util.h"

#include <memory>

#include "fakes.h"
#include "logic/rerank_filter.h"
#include "logic/shared.h"

using namespace suzu::logic;

namespace {

Cand sent(const std::string & text, size_t end) {
    Cand c;
    c.text = text;
    c.start = 0;
    c.end = end;
    c.type = "sentence";
    return c;
}

struct Run {
    std::vector<std::string> out;
    int calls = 0;
    SelectInfo::PostHead post_head = SelectInfo::PostHead::Unchanged;
};

Run run(const std::string & input, const std::vector<Cand> & native, std::optional<TypoOutcome> typo,
        const char * enabled = nullptr, int repeat = 1) {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-typo";
    host.cfg.v["translator/dictionary"] = "suzu";
    if (enabled) host.cfg.v["llm_rerank/typo"] = enabled;
    host.sid = std::string("typo_") + (enabled ? enabled : "default");
    host.in = input;
    host.opts["ai_rerank"] = true;
    t::FakeBackend ai;
    ai.score_of = [](const std::string &) -> std::optional<double> { return -10.0; };
    ai.typo_r = typo;
    shared().filter_cache.reset();
    shared().cand_cap.reset();
    auto st = std::make_unique<SessionState>();
    st->history = {"今天天气不错"};
    Run r;
    for (int k = 0; k < repeat; k++) {
        std::vector<Cand> cands = native;
        for (size_t i = 0; i < cands.size(); i++) cands[i].src = static_cast<int>(i);
        RerankFilter filter(host, *st, &ai);
        size_t j = 0;
        auto head = filter.begin([&]() -> std::optional<Cand> {
            if (j >= cands.size()) return std::nullopt;
            return cands[j++];
        });
        r.out.clear();
        if (st->select_info) r.post_head = st->select_info->post_head;
        for (auto & c : head) r.out.push_back(c.text);
    }
    r.calls = ai.typo_calls;
    return r;
}

TypoOutcome corr(const std::string & text, double cost, std::optional<double> margin) {
    TypoOutcome o;
    o.ok = true;
    o.text = text;
    o.cost = cost;
    o.margin = margin;
    return o;
}

bool has(const std::vector<std::string> & v, const std::string & s) {
    for (auto & x : v) if (x == s) return true;
    return false;
}

}  // namespace

TCASE("typo_insert") {
    // shuirujiu（r 错成 j 之外的情形一律用假后端）：精确首选“水如酒”，纠错“输入法”
    const std::vector<Cand> zh = {sent("水如酒", 9), sent("睡入酒", 9)};
    auto win = run("shuirujiu", zh, corr("输入法", 2, 6.0));   // 6 / 2 = 3 >= 2.03
    CHECK(!win.out.empty() && win.out[0] == "输入法");
    CHECK(win.post_head == SelectInfo::PostHead::Typo);
    CHECK(has(win.out, "水如酒"));
    auto lose = run("shuirujiu", zh, corr("输入法", 3, 6.0));  // 2 < 2.03
    CHECK(!lose.out.empty() && lose.out[0] == "水如酒");
    CHECK(lose.post_head == SelectInfo::PostHead::Unchanged);
    CHECK(!has(lose.out, "输入法"));
    auto empty_exact = run("shuirujiu", zh, corr("输入法", 3, std::nullopt));   // 精确词图为空：直接置顶
    CHECK(!empty_exact.out.empty() && empty_exact.out[0] == "输入法");
    // 已在列表里：移到首位，不重复
    auto moved = run("shuirujiu", zh, corr("睡入酒", 2, 6.0));
    CHECK(moved.out.size() >= 2 && moved.out[0] == "睡入酒" && moved.out[1] == "水如酒");
    // 开关关闭、无纠错、非小写输入都不插
    auto off = run("shuirujiu", zh, corr("输入法", 2, 6.0), "false");
    CHECK(!off.out.empty() && off.out[0] == "水如酒" && off.calls == 0);
    TypoOutcome none;
    none.ok = true;
    auto nothing = run("shuirujiu", zh, none);
    CHECK(!nothing.out.empty() && nothing.out[0] == "水如酒");
    auto upper = run("shuiRujiu", zh, corr("输入法", 2, 6.0));
    CHECK(upper.calls == 0);
    TypoOutcome timeout;
    timeout.why = "timeout";
    auto retry = run("shuirujiu", zh, timeout, nullptr, 2);
    CHECK(retry.calls == 2 && retry.out == off.out);
    auto short_input = run("sh", zh, corr("输入法", 2, 6.0));
    CHECK(short_input.calls == 0);
    // 同一（上文, 输入）只问一次
    auto twice = run("shuirujiu", zh, corr("输入法", 2, 6.0), nullptr, 3);
    CHECK(twice.calls == 1);
}
