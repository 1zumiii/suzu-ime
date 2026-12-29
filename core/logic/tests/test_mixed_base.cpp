// 小写中英混输的比较基线：词图纯中文分认不出 Rime 能容错的拼写时，取实际中文首选的模型分
#include "test_util.h"

#include <map>
#include <memory>

#include "fakes.h"
#include "logic/rerank_filter.h"
#include "logic/shared.h"
#include "logic/yield_top.h"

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

// 跑一次过滤器，返回输出的候选文字
std::vector<std::string> run(const std::string & input, const std::vector<Cand> & native,
                             const std::map<std::string, double> & scores, const std::string & mixed_text,
                             double mixed_score, std::optional<double> plain, bool use_base,
                             const char * ambiguous = nullptr, std::vector<MixedOptions> * seen = nullptr,
                             const char * score_fail = nullptr, bool latin_scored = false,
                             std::optional<std::vector<PathScore>> lattice = std::nullopt) {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-mixed-base";
    host.cfg.v["translator/dictionary"] = "suzu";
    if (!use_base) host.cfg.v["llm_rerank/mixed_lower_base"] = "false";
    if (ambiguous) host.cfg.v["llm_rerank/mixed_ambiguous"] = ambiguous;
    // 过滤器配置按方案缓存，每种配置用不同的方案名
    host.sid = std::string(use_base ? "mixed_base_on" : "mixed_base_off") + (ambiguous ? std::string("_amb_") + ambiguous : "");
    host.in = input;
    host.opts["ai_rerank"] = true;
    t::FakeBackend ai;
    ai.score_of = [&](const std::string & s) -> std::optional<double> {
        auto it = scores.find(s);
        if (it == scores.end()) return std::nullopt;
        return it->second;
    };
    if (score_fail) ai.fail_why = score_fail;
    MixedOutcome m;
    m.ok = true;
    m.paths.push_back({mixed_text, mixed_score});
    m.plain = plain;
    m.latin_scored = latin_scored;
    ai.mix = m;
    ai.lat = std::move(lattice);
    shared().filter_cache.reset();
    shared().cand_cap.reset();
    auto st = std::make_unique<SessionState>();
    st->history = {"今天天气不错"};
    std::vector<Cand> cands = native;
    for (size_t i = 0; i < cands.size(); i++) cands[i].src = static_cast<int>(i);
    RerankFilter filter(host, *st, &ai);
    size_t k = 0;
    auto head = filter.begin([&]() -> std::optional<Cand> {
        if (k >= cands.size()) return std::nullopt;
        return cands[k++];
    });
    std::vector<std::string> out;
    for (auto & c : head) out.push_back(c.text);
    if (input == "dianzhondian") {
        auto expected = use_base ? SelectInfo::PostHead::Unchanged : SelectInfo::PostHead::Mixed;
        CHECK(st->select_info && st->select_info->post_head == expected);
    }
    if (seen) *seen = ai.mixed_opts;
    return out;
}

bool has(const std::vector<std::string> & v, const std::string & s) {
    for (auto & x : v) if (x == s) return true;
    return false;
}

}  // namespace

TCASE("mixed_lower_base") {
    // dianzhondian：词图认不出 zhon，纯中文分很差（-40）；实际首选“典中典”模型分 -20，混输路径 -25
    const std::vector<Cand> zh = {sent("典中典", 12), sent("店中店", 12)};
    const std::map<std::string, double> zs = {{"典中典", -20}, {"店中店", -22}};
    auto oldb = run("dianzhondian", zh, zs, "点赞hon点", -25, -40, false);
    CHECK(!oldb.empty() && oldb[0] == "点赞 hon 点");   // 旧基线：分差 15，置顶
    auto newb = run("dianzhondian", zh, zs, "点赞hon点", -25, -40, true);    CHECK(!newb.empty() && newb[0] == "典中典");
    CHECK(!has(newb, "点赞 hon 点"));                    // 新基线：分差 -5，不显示

    // 真正夹英文的：中文首选本身分低（-27），混输 -18，分差 9 ≥ 置顶门槛 8
    const std::vector<Cand> en = {sent("今天的特色太过了", 18), sent("今天的", 9)};
    const std::map<std::string, double> es = {{"今天的特色太过了", -27}, {"今天的", -12}};
    auto pos = run("jintiandetestguole", en, es, "今天的test过了", -18, -30, true);
    CHECK(!pos.empty() && pos[0] == "今天的 test 过了");

    // 分差在展示与置顶门槛之间（1 ≤ 3 < 8）：放第二位
    auto mid = run("jintiandetestguole", en, es, "今天的test过了", -24, -30, true);
    CHECK(mid.size() >= 2 && mid[0] == "今天的特色太过了" && mid[1] == "今天的 test 过了");
}

TCASE("mixed_ambiguous_switch") {
    // 高歧义英文识别：设置项默认关，打开后混输请求带上 lower_ambiguous
    const std::vector<Cand> zh = {sent("我在写不过", 11)};
    const std::map<std::string, double> zs = {{"我在写不过", -20}};
    std::vector<MixedOptions> off, on;
    run("wozaixiebug", zh, zs, "我在写bug", -30, -20, true, nullptr, &off);
    CHECK(!off.empty());
    for (auto & o : off) CHECK(o.lower && !o.lower_ambiguous);
    run("wozaixiebug", zh, zs, "我在写bug", -30, -20, true, "true", &on);
    CHECK(!on.empty());
    for (auto & o : on) CHECK(o.lower && o.lower_ambiguous);
}

TCASE("mixed_upper_missing_plain") {
    // 同步模式下带大写输入但纯拼音基线分超时缺失：存在覆盖全串的纯中文候选时，不强行置顶，先排第 2
    const std::vector<Cand> full_zh = {sent("我在写不过", 11), sent("我在写", 7)};
    const std::map<std::string, double> zs = {{"我在写不过", -20}};
    auto demoted = run("wozaixieBug", full_zh, zs, "我在写Bug", -18, std::nullopt, true);
    CHECK(demoted.size() >= 2 && demoted[0] == "我在写不过" && demoted[1] == "我在写 Bug");

    // 存在基线分且分差达标时正常置顶
    auto promoted = run("wozaixieBug", full_zh, zs, "我在写Bug", -18, -25.0, true);
    CHECK(!promoted.empty() && promoted[0] == "我在写 Bug");

    // 无法拼成覆盖全串纯中文的大写混输（如 gebiCodex），无基线分时仍正常置顶
    const std::vector<Cand> partial = {sent("隔壁", 4)};
    auto pure_upper = run("gebiCodex", partial, {}, "隔壁Codex", -15, std::nullopt, true);
    CHECK(!pure_upper.empty() && pure_upper[0] == "隔壁 Codex");
}

TCASE("mixed_lower_unscored_head") {
    // 上文不足时不打分：don 靠 Rime 容错拼写才是 dong，词图纯中文分（-20）认不出“东西”，分差 10 不能当真，混输最多第 2
    const std::vector<Cand> zh = {sent("东西", 5), sent("洞悉", 5)};
    auto capped = run("donxi", zh, {}, "don西", -10, -20, true, nullptr, nullptr, "no_context");
    CHECK(capped.size() >= 2 && capped[0] == "东西" && capped[1] == "don 西");

    // 关掉基线修正时保持旧行为：置顶
    auto old = run("donxi", zh, {}, "don西", -10, -20, false, nullptr, nullptr, "no_context");
    CHECK(!old.empty() && old[0] == "don 西");

    // 有分时照常比较：首选分低于混输 8 分以上仍置顶
    auto scored = run("donxi", zh, {{"东西", -30}, {"洞悉", -32}}, "don西", -10, -20, true);
    CHECK(!scored.empty() && scored[0] == "don 西");
}

TCASE("mixed_mode_setting") {
    // 设置页“混输模式”：0 关闭，1 仅大写开头，2 大小写；有它时覆盖 mixed、mixed_lower 两个开关
    auto load = [](const char * mode, const char * lower = nullptr) {
        t::FakeConfig c;
        if (mode) c.v["llm_rerank/mixed_mode"] = mode;
        if (lower) c.v["llm_rerank/mixed_lower"] = lower;
        return FilterConfig::load(c);
    };
    auto none = load(nullptr);
    CHECK(none.mixed && none.mixed_lower);
    auto legacy = load(nullptr, "false");
    CHECK(legacy.mixed && !legacy.mixed_lower);
    auto off = load("0", "true");
    CHECK(!off.mixed && !off.mixed_lower);
    auto upper = load("1", "true");
    CHECK(upper.mixed && !upper.mixed_lower);
    auto both = load("2", "false");
    CHECK(both.mixed && both.mixed_lower);
}

TCASE("mixed_latin_scored") {
    // 英文按中文替身打过分：引擎把“开户 ill”排在最前，模型分比不过整段中文首选时让到第二
    Cand en = sent("开户 ill", 8);
    en.base = BaseScore{};
    const std::vector<Cand> native = {en, sent("开回来了", 8), sent("开回来", 8)};
    const std::map<std::string, double> zs = {{"开回来了", -12.7}, {"开回来", -15}};
    auto zh = run("kaihuill", native, zs, "开户ill", -24.8, std::nullopt, true, nullptr, nullptr, nullptr, true);
    CHECK(zh.size() >= 2 && zh[0] == "开回来了" && zh[1] == "开户 ill");

    // 英文说得通时照样排第一，只出现一次
    auto lat = run("kaihuill", native, zs, "开户ill", -9, std::nullopt, true, nullptr, nullptr, nullptr, true);
    CHECK(lat.size() >= 2 && lat[0] == "开户 ill" && lat[1] == "开回来了");

    // 词典没收录、仍是固定分的英文：照旧听引擎的
    auto fixed = run("kaihuill", native, zs, "开户ill", -24.8, std::nullopt, true);
    CHECK(!fixed.empty() && fixed[0] == "开户 ill");

    // 词图里最好的整句就是纯中文：英文同样让到第二
    auto pure = run("kaihuill", native, zs, "开回来了", -12.7, std::nullopt, true);
    CHECK(pure.size() >= 2 && pure[0] == "开回来了" && pure[1] == "开户 ill");

    // 没有上文，中文只剩词图分：词图读出的字数和首选不同，说明认不出这个拼写，分数不能当真，英文不排第一
    const std::vector<Cand> item = {sent("东西真好", 12), sent("东西", 5)};
    auto alone = [&](const char * read) {
        return run("donxizhenhao", item, {}, "don喜真好", -20, std::nullopt, true, nullptr, nullptr, "no_context", true, std::vector<PathScore>{{read, -30}});
    };
    auto other = alone("的哦你喜真好");
    CHECK(other.size() >= 2 && other[0] == "东西真好" && other[1] == "don 喜真好");
    // 字数对得上时照常比分
    auto same = alone("东西真好");
    CHECK(!same.empty() && same[0] == "don 喜真好");

    // 引擎没认出英文、只有模型给出：分数高就排第一，差得远不显示
    const std::vector<Cand> only = {sent("我在写不过", 11), sent("我在", 5)};
    const std::map<std::string, double> os = {{"我在写不过", -24}, {"我在", -6}};
    auto up = run("wozaixiebug", only, os, "我在写bug", -18, -24, true, "true", nullptr, nullptr, true);
    CHECK(!up.empty() && up[0] == "我在写 bug");
    auto hide = run("wozaixiebug", only, os, "我在写bug", -30, -24, true, "true", nullptr, nullptr, true);
    CHECK(!has(hide, "我在写 bug"));
}

TCASE("mixed_settle_latin") {
    // 用过的 bug 排在“不过”前面，AI 标在重排选出的“不过”上
    const auto make = [](bool contested) {
        Cand en = sent("bug", 3), zh = sent("不过", 3), part = sent("不", 1);
        en.contested = contested;
        en.src = 0;
        zh.comment = "◇";
        return std::vector<Cand>{en, part, zh};
    };
    auto a = make(true);
    settle_latin(a, "bug", "◇", false, true);    // 中文赢了：打完整段的中文到最前，标记跟着它
    CHECK(a[0].text == "不过" && a[0].comment == "◇" && a[1].text == "bug");
    auto b = make(true);
    settle_latin(b, "bug", "◇", true, false);    // 英文赢了：标记移到英文上，只留一个
    CHECK(b[0].text == "bug" && b[0].comment == "◇" && b[0].shadow && b[2].comment.empty());
    auto c = make(false);
    settle_latin(c, "bug", "◇", false, true);    // 没有常用的拼音词相争：不动
    CHECK(c[0].text == "bug" && c[2].comment == "◇");
}

TCASE("mixed_latin_yield") {
    // “不过”以前选过很多次、也连着改选过，模型明确要 bug 时仍不让位；分差很小时才听改选的
    shared().pairs.reset_all();
    shared().pairs.init((t::fresh_dir("latin_yield") / "recent_pairs.tsv").string());
    for (int i = 0; i < 40; i++) shared().pairs.record_selection(std::nullopt, "bug", "不过", 2, "bug");
    const auto top = [&](double en, double zh) {
        SessionState st;
        st.rerank.emplace();
        st.rerank->score_input = "bug";
        st.rerank->score_lam = 1;
        st.rerank->scores = {{"bug", en}, {"不过", zh}};
        std::vector<Cand> c = {sent("bug", 3), sent("不过", 3)};
        yield_top(c, "bug", "◇", st, true);
        return c[0].text;
    };
    CHECK(top(-4.8, -11.4) == "bug");
    CHECK(top(-7.0, -7.0) == "不过");
    shared().pairs.reset_all();
}
