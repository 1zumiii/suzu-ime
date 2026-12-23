// 键盘误触纠错的插入判定：模型分差 / 代价达到阈值才显示，够大才排到首位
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
    std::string head;   // 最后一次交给后端的首位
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
    r.head = ai.typo_head;
    return r;
}

TypoOutcome corr(const std::string & text, double cost, std::optional<double> margin,
                 std::optional<double> head_margin = std::nullopt) {
    TypoOutcome o;
    o.ok = true;
    o.text = text;
    o.cost = cost;
    o.margin = margin;
    o.head_margin = head_margin;
    return o;
}

// 词典里的词：exact 为按拼音一字不差打出来的，own 为个人词频高出词库的部分
Cand entry(const std::string & text, size_t end, bool exact, double own = 0, double slip = 0) {
    Cand c = word(text, end, "");
    c.comment.clear();
    c.base = BaseScore{0, slip, own};
    c.exact = exact;
    return c;
}

bool has(const std::vector<std::string> & v, const std::string & s) {
    for (auto & x : v) if (x == s) return true;
    return false;
}

}  // namespace

TCASE("typo_insert") {
    // shuirujiu（r 错成 j 之外的情形一律用假后端）：精确首选“水如酒”，纠错“输入法”
    const std::vector<Cand> zh = {sent("水如酒", 9), sent("睡入酒", 9)};
    auto win = run("shuirujiu", zh, corr("输入法", 2, 6.0));   // 6 / 2 = 3 >= 1.85
    CHECK(!win.out.empty() && win.out[0] == "输入法");
    CHECK(win.post_head == SelectInfo::PostHead::Typo);
    CHECK(has(win.out, "水如酒"));
    // 把握不够大：放第二位，原来的首位（带 AI 标的）不动
    auto second = run("shuirujiu", zh, corr("输入法", 3, 6.0));   // 1.85 <= 2 < 3
    CHECK(second.out.size() == 2 && second.out[0] == "水如酒" && second.out[1] == "输入法");
    CHECK(second.post_head == SelectInfo::PostHead::Unchanged);
    auto listed = run("shuirujiu", zh, corr("睡入酒", 3, 6.0));   // 已在第二位
    CHECK(listed.out.size() == 2 && listed.out[0] == "水如酒" && listed.out[1] == "睡入酒");
    auto lose = run("shuirujiu", zh, corr("输入法", 4, 6.0));  // 1.5 < 1.85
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

TCASE("typo_insert_vs_head") {
    // #8 shi yon：首位“使用”是 Rime 补全末音节读出的，不在 Suzu 词典索引的精确池里。和精确池比，纠错“是因”分差很大；
    // 和首位比，分差是负的，不该插
    const std::vector<Cand> shiyon = {word("使用", 6, "shǐ yòng"), word("是用", 6, "shì yòng")};
    auto keep = run("shiyon", shiyon, corr("是因", 2, 12.0, -3.0));
    CHECK(keep.head == "使用");
    CHECK(!keep.out.empty() && keep.out[0] == "使用");
    CHECK(!has(keep.out, "是因"));
    CHECK(keep.post_head == SelectInfo::PostHead::Unchanged);
    // 精确池为空时也按首位分差判定，不再直接置顶
    auto keep_empty = run("shiyon", shiyon, corr("是因", 2, std::nullopt, -3.0));
    CHECK(!keep_empty.out.empty() && keep_empty.out[0] == "使用");
    // #8 bao ci：模糊音读出的“保持”同理
    auto fuzzy_head = run("baoci", {word("保持", 5, "bǎo chí")}, corr("保底", 3, 12.0, 1.0));
    CHECK(!fuzzy_head.out.empty() && fuzzy_head.out[0] == "保持");
    // 真误触：纠错同时胜过精确池首选和首位才插（xuihua→对话，首位“绣花”是派生拼写读出的）
    auto derived = run("xuihua", {word("绣花", 6, "xiù huā")}, corr("对话", 2, 8.0, 6.0));
    CHECK(!derived.out.empty() && derived.out[0] == "对话");
    // 只胜过首位不够：打字途中 ruya 的首位“儒雅”模型分低，纠错“如它”对它分差大，对精确池首选分差小，不插
    auto midword = run("ruya", {word("儒雅", 4, "rú yǎ")}, corr("如它", 2, 1.0, 8.0));
    CHECK(!midword.out.empty() && midword.out[0] == "儒雅");
    // 首位没覆盖整段：不传首位，照旧和精确池比
    std::vector<Cand> part = {word("使", 3, "shǐ"), word("是", 3, "shì")};
    auto partial = run("shiyon", part, corr("是因", 2, 12.0));
    CHECK(partial.head.empty());
    CHECK(!partial.out.empty() && partial.out[0] == "是因");
    // 后端给不出首位分差（首位含英文等）：退回精确池分差
    auto fallback = run("shiyon", shiyon, corr("是因", 2, 12.0));
    CHECK(!fallback.out.empty() && fallback.out[0] == "是因");
}

TCASE("typo_yields_to_typed_right") {
    const auto sure = corr("那几秒", 2, 8.0);   // 4 >= 3，把握够大
    const auto first = [&](const std::vector<Cand> & c) { return run("hajimi", c, sure).out; };
    // 首位是打对了的词：纠错只排第二
    auto exact = first({entry("哈基米", 6, true), entry("哈吉米", 6, true)});
    CHECK(exact.size() == 3 && exact[0] == "哈基米" && exact[1] == "那几秒");
    // 常选的词，即使是简拼打的
    auto own = first({entry("哈基米", 6, false, 2.0)});
    CHECK(own.size() == 2 && own[0] == "哈基米");
    // 简拼凑上的词、靠误触得来的词、拼出来的句子：照旧看把握
    CHECK(first({entry("哈基米", 6, false)})[0] == "那几秒");
    CHECK(first({entry("哈基米", 6, true, 2.0, -7)})[0] == "那几秒");
    CHECK(first({sent("哈基米", 6)})[0] == "那几秒");
    // 给这串编码设过候选映射，就是有意这么打的
    Cand mapped = word("哈!", 6, "");
    mapped.type = "emoji_custom_head";
    mapped.comment.clear();
    auto keyed = first({sent("哈基米", 6), mapped});
    CHECK(keyed.size() == 3 && keyed[0] == "哈基米" && keyed[1] == "哈!" && keyed[2] == "那几秒");
}
