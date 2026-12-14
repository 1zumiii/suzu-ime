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

// Rime 词条：comment 是方案 spelling_hints 给的读音（［］包着）
Cand word(const std::string & text, size_t end, const std::string & reading) {
    Cand c = sent(text, end);
    c.type = "phrase";
    c.comment = "［" + reading + "］";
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

TCASE("typo_insert_tail_completion") {
    // #8 shi yon：Rime 把没打完的末音节 yon 补全成 yong，首位“使用”；Suzu 词典索引不认 yon，精确池只有“是哟呢”之类，
    // 纠错 yon→yin 的“是因”对它分差很大。首位只靠补全末音节读出时，不插纠错，也不问后端。
    const std::vector<Cand> shiyon = {word("使用", 6, "shǐ yòng"), word("是用", 6, "shì yòng"), word("试用", 6, "shì yòng")};
    auto keep = run("shiyon", shiyon, corr("是因", 2, 12.0));
    CHECK(!keep.out.empty() && keep.out[0] == "使用");
    CHECK(!has(keep.out, "是因"));
    CHECK(keep.post_head == SelectInfo::PostHead::Unchanged);
    CHECK(keep.calls == 0);
    // 精确词图为空（没有分差）时同样不插
    auto keep_empty = run("shiyon", shiyon, corr("是因", 2, std::nullopt));
    CHECK(!keep_empty.out.empty() && keep_empty.out[0] == "使用");

    // 模糊音、派生拼写读出的首位照旧判定：这类输入多是真误触（xuihua→对话，F3 开发集里占多数）
    auto fuzzy_head = run("baoci", {word("保持", 5, "bǎo chí")}, corr("保底", 3, 12.0));
    CHECK(!fuzzy_head.out.empty() && fuzzy_head.out[0] == "保底");
    auto derived = run("xuihua", {word("绣花", 6, "xiù huā")}, corr("对话", 2, 12.0));
    CHECK(!derived.out.empty() && derived.out[0] == "对话");
    // 中间音节没打完不算补全（dayint：yin 不是末音节）
    auto mid = run("dayint", {word("答应他", 6, "dā yìng tā")}, corr("答应", 2, 12.0));
    CHECK(!mid.out.empty() && mid.out[0] == "答应");

    // 对照：首位按打全的音节读得通（精确池里也有它），照旧按分差判定
    auto strict = run("baoci", {word("褒词", 5, "bāo cí")}, corr("保底", 3, 12.0));
    CHECK(!strict.out.empty() && strict.out[0] == "保底");
    const std::vector<Cand> shiyong = {word("使用", 7, "shǐ yòng"), word("是用", 7, "shì yòng")};
    auto full = run("shiyong", shiyong, corr("适应", 2, 12.0));
    CHECK(!full.out.empty() && full.out[0] == "适应");
    // 简拼（只打声母）是索引认得的写法：照旧判定
    auto abbrev = run("shiy", {word("使用", 4, "shǐ yòng"), word("是用", 4, "shì yòng")}, corr("是以", 2, 12.0));
    CHECK(!abbrev.out.empty() && abbrev.out[0] == "是以");
    auto zh_initial = run("shuzh", {word("书桌", 5, "shū zhuō")}, corr("书柜", 2, 12.0));
    CHECK(!zh_initial.out.empty() && zh_initial.out[0] == "书柜");
    // 首位没覆盖整段：不看读音，照旧判定
    std::vector<Cand> part = {word("使", 3, "shǐ"), word("是", 3, "shì")};
    auto partial = run("shiyon", part, corr("是因", 2, 12.0));
    CHECK(!partial.out.empty() && partial.out[0] == "是因");
}
