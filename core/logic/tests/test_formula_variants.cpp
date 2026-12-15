#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "fakes.h"
#include "logic/context_text.h"
#include "logic/formula_variants.h"
#include "logic/personal_pairs.h"
#include "logic/recent_words.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"
#include "logic/shared.h"
#include "test_util.h"

namespace {

using namespace suzu::logic;

class FormulaFakeHost : public t::FakeHost {
public:
    std::map<std::pair<std::string, std::string>, std::vector<ExactDictEntry>> exact_dict;

    std::vector<ExactDictEntry> lookup_exact_phrase(const std::string & syl1,
                                                    const std::string & syl2,
                                                    int limit) override {
        auto it = exact_dict.find({syl1, syl2});
        if (it == exact_dict.end()) return {};
        std::vector<ExactDictEntry> out;
        for (const auto & e : it->second) {
            out.push_back(e);
            if (static_cast<int>(out.size()) >= limit) break;
        }
        return out;
    }
};

class FormulaFakeAi : public AiBackend {
public:
    bool ready = true;
    AsyncScoreOutcome::State mode = AsyncScoreOutcome::State::Ready;
    std::map<std::string, std::unordered_map<std::string, double>> scores_by_ctx;
    int async_calls = 0;
    std::vector<std::string> last_cands;
    std::string last_ctx;

    ScoreOutcome score(const std::string &, const std::vector<std::string> &, bool) override { return {}; }
    bool prepare(const std::string &) override { return ready; }
    bool is_ready() override { return ready; }

    AsyncScoreOutcome score_async(const std::string & ctx, const std::vector<std::string> & cands, const std::string &, bool submit) override {
        if (submit) async_calls++;
        last_ctx = ctx;
        last_cands = cands;
        AsyncScoreOutcome o;
        if (!ready) {
            o.state = AsyncScoreOutcome::State::Unavailable;
            o.why = "not_ready";
            return o;
        }
        o.state = mode;
        if (mode == AsyncScoreOutcome::State::Ready) {
            auto it = scores_by_ctx.find(ctx);
            if (it != scores_by_ctx.end()) o.scores = it->second;
            o.rank = cands;
        } else if (mode == AsyncScoreOutcome::State::Pending) {
            o.why = "queued";
        } else {
            o.why = "unavailable";
        }
        return o;
    }
};

const char * kSpecYaml = R"YAML(
version: 1
sets:
  elements: [[碳, tan], [氖, nai], [氚, chuan]]
  pairs: [[沟槽, "gou cao"], [恶心, "e xin"]]
rules:
  - id: open-repeat
    inverse: AA又BB
    context: source
  - id: open-double
    inverse: AABB
    context: source
  - id: jimi
    source: elements
    form: "{1}基米"
    spelling: "{1} ji mi"
  - id: repeat
    source: pairs
    form: "{1}{1}又{2}{2}"
    spelling: "{1} {1} you {2} {2}"
    context: source
  - id: gaga
    form: "谷谷歌歌"
    spelling: "gu gu ga ga"
)YAML";

}  // namespace

TCASE("formula_yaml_compile_spec_and_preview") {
    auto r = compile_variants_yaml(kSpecYaml, 1);
    CHECK(r.ok);
    CHECK(r.errors.empty());
    CHECK(r.snapshot != nullptr);
    CHECK_EQ(r.snapshot->compiled_item_count, static_cast<size_t>(6));
    CHECK_EQ(r.snapshot->inverse_rules.size(), static_cast<size_t>(2));
    CHECK_EQ(r.snapshot->alias_index.size(), static_cast<size_t>(1));
    CHECK_EQ(r.snapshot->set_index.size(), static_cast<size_t>(5));

    std::string j = formula_validate_json(kSpecYaml);
    CHECK(j.find("\"ok\":true") != std::string::npos);
    CHECK(j.find("碳基米") != std::string::npos);
    CHECK(j.find("谷谷歌歌") != std::string::npos);
}

TCASE("formula_yaml_rejects_unsafe_and_invalid") {
    // 未知版本
    CHECK(!compile_variants_yaml("version: 2\nrules: []\n").ok);
    // YAML 自定义标签与锚点/别名
    CHECK(!compile_variants_yaml("version: 1\nrules:\n  - id: !bad x\n    form: 碳基米\n    spelling: tan ji mi\n").ok);
    CHECK(!compile_variants_yaml("version: 1\nrules:\n  - id: &a x\n    form: *a\n    spelling: tan ji mi\n").ok);
    // 非法 UTF-8
    CHECK(!compile_variants_yaml(std::string("version: 1\nrules:\n  - id: a\n    form: \xFF\xFE\n    spelling: a\n")).ok);
    // 控制字符
    CHECK(!compile_variants_yaml(std::string("version: 1\nrules:\n  - id: a\n    form: \"a\x07b\"\n    spelling: a\n")).ok);
    // 重复 id
    CHECK(!compile_variants_yaml("version: 1\nrules:\n  - id: dup\n    form: 甲\n    spelling: jia\n  - id: dup\n    form: 乙\n    spelling: yi\n").ok);
    // 越界变量引用（单字词用 {2}）
    CHECK(!compile_variants_yaml("version: 1\nsets:\n  s: [[碳, tan]]\nrules:\n  - id: r\n    source: s\n    form: \"{1}{2}\"\n    spelling: \"{1} {2}\"\n").ok);
    // 无源词却设 context: source
    CHECK(!compile_variants_yaml("version: 1\nrules:\n  - id: r\n    form: 谷谷歌歌\n    spelling: gu gu ga ga\n    context: source\n").ok);
    // 超过 1 MiB
    std::string huge(kFormulaMaxFileBytes + 10, ' ');
    CHECK(!compile_variants_yaml(huge).ok);
    // 超过 32 码点输出
    std::string long_out;
    for (int i = 0; i < 33; ++i) long_out += "碳";
    CHECK(!compile_variants_yaml("version: 1\nrules:\n  - id: r\n    form: \"" + long_out + "\"\n    spelling: tan\n").ok);
    // 超过 16 音节
    std::string long_sp;
    for (int i = 0; i < 17; ++i) long_sp += (i ? " a" : "a");
    CHECK(!compile_variants_yaml("version: 1\nrules:\n  - id: r\n    form: 啊\n    spelling: \"" + long_sp + "\"\n").ok);
}

TCASE("formula_store_keeps_last_good_snapshot") {
    auto dir = t::fresh_dir("formula_store");
    FormulaStore store;
    // 文件不存在：默认空
    store.refresh(dir.string(), true);
    CHECK(store.current()->empty());

    // 首次加载坏文件：保持空（禁用公式）
    t::spit(dir / kFormulaFileName, "version: 99\n");
    store.refresh(dir.string(), true);
    CHECK(store.current()->empty());

    // 写入有效文件：加载成功
    t::spit(dir / kFormulaFileName, kSpecYaml);
    store.refresh(dir.string(), true);
    CHECK(!store.current()->empty());
    uint64_t good_ver = store.current()->version;

    // 损坏文件：保留上一个有效快照
    t::spit(dir / kFormulaFileName, "version: 1\nrules:\n  - id: bad\n    inverse: UNKNOWN\n");
    store.refresh(dir.string(), true);
    CHECK(!store.current()->empty());
    CHECK_EQ(store.current()->version, good_ver);
}

TCASE("formula_exact_trigger_lookup_and_generalization") {
    auto r = compile_variants_yaml(kSpecYaml, 1);
    CHECK(r.ok);
    FormulaFakeHost host;
    FormulaFakeAi ai;

    // 未命中：部分前缀、无关词、非法隔音
    for (const char * bad : {"tan", "tanji", "hajimi", "eeyouxin", "t'anjimi", "'tanjimi", "tanjimi'", "tan''jimi"}) {
        FormulaEvalInput in{bad, "今天天气不错", true, false, true};
        auto m = evaluate_formula(*r.snapshot, in, host, &ai);
        CHECK(!m.matched);
    }
    CHECK_EQ(ai.async_calls, 0);

    // 词集查表：tanjimi / naijimi / chuanjimi / 带合法隔音边界，不新增打分
    {
        auto m1 = evaluate_formula(*r.snapshot, {"tanjimi", "上下文", true, false, true}, host, &ai);
        CHECK(m1.matched);
        CHECK_EQ(m1.surface, std::string("碳基米"));
        CHECK(m1.semantic.empty());

        auto m2 = evaluate_formula(*r.snapshot, {"nai'ji'mi", "上下文", true, false, true}, host, &ai);
        CHECK(m2.matched);
        CHECK_EQ(m2.surface, std::string("氖基米"));

        auto m3 = evaluate_formula(*r.snapshot, {"chuanjimi", "上下文", true, false, true}, host, &ai);
        CHECK(m3.matched);
        CHECK_EQ(m3.surface, std::string("氚基米"));

        auto m4 = evaluate_formula(*r.snapshot, {"gugugaga", "上下文", true, false, true}, host, &ai);
        CHECK(m4.matched);
        CHECK_EQ(m4.surface, std::string("谷谷歌歌"));
        CHECK(m4.semantic.empty());
    }
    CHECK_EQ(ai.async_calls, 0);

    // 移除显式 pairs/repeat 后验证可逆模板泛化（eeyouxinxin + 未登记原词 kaikaixinxin）
    const char * kInverseOnly = R"YAML(
version: 1
rules:
  - id: open-repeat
    inverse: AA又BB
    context: source
  - id: open-double
    inverse: AABB
    context: source
)YAML";
    auto r2 = compile_variants_yaml(kInverseOnly, 2);
    CHECK(r2.ok);
    host.exact_dict[{"e", "xin"}] = {{"恶心", -5.0, false, true}};
    host.exact_dict[{"gu", "ge"}] = {{"谷歌", -4.0, false, true}};
    // 未核验读音的词必须放弃
    host.exact_dict[{"yi", "xin"}] = {{"一心", -2.0, false, false}};

    auto m_exin = evaluate_formula(*r2.snapshot, {"eeyouxinxin", "太", true, false, true}, host, &ai);
    CHECK(m_exin.matched);
    CHECK_EQ(m_exin.surface, std::string("恶恶又心心"));
    CHECK_EQ(m_exin.semantic, std::string("恶心"));
    CHECK_EQ(ai.async_calls, 0);  // 单解 0 模型请求

    auto m_guge = evaluate_formula(*r2.snapshot, {"gugugege", "搜索", true, false, true}, host, &ai);
    CHECK(m_guge.matched);
    CHECK_EQ(m_guge.surface, std::string("谷谷歌歌"));
    CHECK_EQ(m_guge.semantic, std::string("谷歌"));
    CHECK_EQ(ai.async_calls, 0);

    auto m_unverified = evaluate_formula(*r2.snapshot, {"yiyiyouxinxin", "太", true, false, true}, host, &ai);
    CHECK(!m_unverified.matched);

    // 受限输入不触发
    auto m_restricted = evaluate_formula(*r2.snapshot, {"eeyouxinxin", "太", true, /*restricted=*/true, true}, host, &ai);
    CHECK(!m_restricted.matched);
}

TCASE("formula_homophone_disambiguation_and_fallback") {
    const char * kInv = "version: 1\nrules:\n  - id: open-repeat\n    inverse: AA又BB\n    context: source\n";
    auto r = compile_variants_yaml(kInv, 1);
    CHECK(r.ok);

    FormulaFakeHost host;
    // 两个同音二字词：词典权重「高词」(-3.0) > 「低词」(-6.0)
    host.exact_dict[{"e", "xin"}] = {
        {"低词", -6.0, false, true},
        {"高词", -3.0, false, true},
    };
    FormulaFakeAi ai;
    ai.scores_by_ctx["偏向低词"] = {{"高词", -5.0}, {"低词", -1.0}};
    ai.scores_by_ctx["偏向高词"] = {{"高词", -1.0}, {"低词", -5.0}};
    ai.scores_by_ctx["平分"] = {{"高词", -2.0}, {"低词", -2.0}};
    ai.scores_by_ctx["非有限"] = {{"高词", std::numeric_limits<double>::quiet_NaN()},
                                  {"低词", std::numeric_limits<double>::infinity()}};

    // 1. 模型就绪且按上文选出「低词」
    auto m1 = evaluate_formula(*r.snapshot, {"eeyouxinxin", "偏向低词", true, false, true}, host, &ai);
    CHECK(m1.matched && m1.used_model && !m1.used_fallback && !m1.pending_async);
    CHECK_EQ(m1.chosen_source, std::string("低词"));
    CHECK_EQ(m1.surface, std::string("低低又词词"));
    CHECK_EQ(m1.semantic, std::string("低词"));
    CHECK_EQ(ai.async_calls, 1);
    // 送入模型的只有二字原词列表（按确定性回退顺序：高词在前、低词在后）
    CHECK_EQ(ai.last_cands.size(), static_cast<size_t>(2));
    CHECK_EQ(ai.last_cands[0], std::string("高词"));
    CHECK_EQ(ai.last_cands[1], std::string("低词"));

    // 2. 换上文选出「高词」
    auto m2 = evaluate_formula(*r.snapshot, {"eeyouxinxin", "偏向高词", true, false, true}, host, &ai);
    CHECK(m2.matched && m2.used_model);
    CHECK_EQ(m2.chosen_source, std::string("高词"));

    // 3. 平分沿用确定性回退顺序（高词）
    auto m_tie = evaluate_formula(*r.snapshot, {"eeyouxinxin", "平分", true, false, true}, host, &ai);
    CHECK(m_tie.matched && m_tie.used_model);
    CHECK_EQ(m_tie.chosen_source, std::string("高词"));

    // 4. 非有限分数回退确定性排序
    auto m_nan = evaluate_formula(*r.snapshot, {"eeyouxinxin", "非有限", true, false, true}, host, &ai);
    CHECK(m_nan.matched && m_nan.used_fallback && !m_nan.used_model);
    CHECK_EQ(m_nan.chosen_source, std::string("高词"));

    // 5. Pending（后台算，首屏不等待）：立刻返回回退项并标 pending_async
    ai.mode = AsyncScoreOutcome::State::Pending;
    auto m_pend = evaluate_formula(*r.snapshot, {"eeyouxinxin", "偏向低词", true, false, true}, host, &ai);
    CHECK(m_pend.matched && m_pend.pending_async && m_pend.used_fallback);
    CHECK_EQ(m_pend.chosen_source, std::string("高词"));

    std::unordered_set<std::string> submitted;
    FormulaEvalInput input{"eeyouxinxin", "真是", true, false, true, &submitted, "session-1"};
    const int before = ai.async_calls;
    auto first = evaluate_formula_in_sentence(*r.snapshot, input, {}, host, &ai);
    input.raw_input += "a";
    auto next = evaluate_formula_in_sentence(*r.snapshot, input, {}, host, &ai);
    CHECK(first.pending_async && next.pending_async && first.async_key == next.async_key);
    CHECK_EQ(ai.async_calls, before + 1);
    input.scope = "session-2";
    auto fresh = evaluate_formula_in_sentence(*r.snapshot, input, {}, host, &ai);
    CHECK(fresh.async_key != next.async_key);
    CHECK_EQ(ai.async_calls, before + 2);

    // 6. AI 关闭 / 模型未加载 / 无上文：不发请求，走确定性回退
    int calls_before = ai.async_calls;
    auto m_off = evaluate_formula(*r.snapshot, {"eeyouxinxin", "偏向低词", /*ai_enabled=*/false, false, true}, host, &ai);
    CHECK(m_off.matched && m_off.used_fallback && !m_off.pending_async);
    CHECK_EQ(m_off.chosen_source, std::string("高词"));
    CHECK_EQ(ai.async_calls, calls_before);

    ai.ready = false;
    auto m_unready = evaluate_formula(*r.snapshot, {"eeyouxinxin", "偏向低词", true, false, true}, host, &ai);
    CHECK(m_unready.matched && m_unready.used_fallback && !m_unready.pending_async);
    CHECK_EQ(ai.async_calls, calls_before);

    // 7. 权重缺失单列统计，缺值排在有权重之后
    host.exact_dict[{"e", "xin"}] = {
        {"无权", std::nullopt, true, true},
        {"有权", -8.0, false, true},
    };
    auto m_miss = evaluate_formula(*r.snapshot, {"eeyouxinxin", "", false, false, true}, host, &ai);
    CHECK(m_miss.matched && m_miss.weight_missing);
    CHECK_EQ(m_miss.chosen_source, std::string("有权"));
}

TCASE("formula_position_and_natural_reduplication_protection") {
    // 字形判定
    CHECK(is_natural_reduplication("奶奶爷爷"));
    CHECK(is_natural_reduplication("咕咕嘎嘎"));
    CHECK(is_natural_reduplication("高高兴兴"));
    CHECK(is_natural_reduplication("开开心心"));
    CHECK(is_natural_reduplication("沟沟又槽槽"));
    CHECK(is_natural_reduplication("天天又天天"));
    CHECK(!is_natural_reduplication("碳基米"));
    CHECK(!is_natural_reduplication("奶奶爷"));
    CHECK(!is_natural_reduplication("奶奶的爷爷"));

    // 1. 同文且同覆盖去重（kaikaixinxin 已有 开开心心）
    {
        std::vector<FormulaNormalCandView> list = {
            {"开开心心", "phrase", 0, 12, false, false, false, true},
        };
        auto d = decide_formula_position(list, "开开心心", 12);
        CHECK(!d.insert);
    }

    // 2. 反例固定夹具：nainaiyeye 首选为散拼「奶奶爷爷」-> 保留首位，公式「奶奶业业」排第 2 位
    {
        std::vector<FormulaNormalCandView> list = {
            {"奶奶爷爷", "sentence", 0, 10, false, false, /*confirmed_split=*/true, false},
        };
        auto d = decide_formula_position(list, "奶奶业业", 10);
        CHECK(d.insert);
        CHECK_EQ(d.position, static_cast<size_t>(1));
    }

    // 3. gugugaga 首选「咕咕嘎嘎」-> 保留首位，公式「谷谷歌歌」排第 2 位
    {
        std::vector<FormulaNormalCandView> list = {
            {"咕咕嘎嘎", "sentence", 0, 8, false, false, true, false},
        };
        auto d = decide_formula_position(list, "谷谷歌歌", 8);
        CHECK(d.insert);
        CHECK_EQ(d.position, static_cast<size_t>(1));
    }

    // 4. 原首选为 XX又YY 散拼 -> 保留首位
    {
        std::vector<FormulaNormalCandView> list = {
            {"慢慢又长长", "sentence", 0, 13, false, false, true, false},
        };
        auto d = decide_formula_position(list, "曼曼又畅畅", 13);
        CHECK(d.insert);
        CHECK_EQ(d.position, static_cast<size_t>(1));
    }

    // 5. 确认散拼且无保护 -> 排第 1 位
    {
        std::vector<FormulaNormalCandView> list = {
            {"谈机密", "sentence", 0, 7, false, false, true, false},
        };
        auto d = decide_formula_position(list, "碳基米", 7);
        CHECK(d.insert);
        CHECK_EQ(d.position, static_cast<size_t>(0));
    }

    // 6. 词库整词 / 用户整词 / 未知来源 -> 保留首位，排第 2 位
    {
        std::vector<FormulaNormalCandView> whole = {
            {"谈机密", "phrase", 0, 7, false, false, false, true},
        };
        auto d1 = decide_formula_position(whole, "碳基米", 7);
        CHECK(d1.insert && d1.position == 1);

        std::vector<FormulaNormalCandView> unknown = {
            {"谈机密", "ai_gen", 0, 7, false, false, false, false},
        };
        auto d2 = decide_formula_position(unknown, "碳基米", 7);
        CHECK(d2.insert && d2.position == 1);
    }

    // 7. 用户置顶 / 受保护候选映射前缀 -> 排在前缀之后
    {
        std::vector<FormulaNormalCandView> pinned = {
            {"置顶词", "phrase", 0, 7, /*pinned=*/true, false, false, true},
            {"表情😀", "emoji", 0, 7, false, /*protected_mapping=*/true, false, false},
            {"谈机密", "sentence", 0, 7, false, false, true, false},
        };
        auto d = decide_formula_position(pinned, "碳基米", 7);
        CHECK(d.insert);
        CHECK_EQ(d.position, static_cast<size_t>(2));
    }
}

TCASE("formula_next_segment_context_and_learning_isolation") {
    // 1. 仅替换末尾最后一次 surface，不替换较早的同文
    CHECK_EQ(apply_formula_context("真是恶恶又心心", "恶恶又心心", "恶心", true), std::string("真是恶心"));
    CHECK_EQ(apply_formula_context("恶恶又心心真是恶恶又心心", "恶恶又心心", "恶心", true),
             std::string("恶恶又心心真是恶心"));
    // 后缀不符：不替换
    CHECK_EQ(apply_formula_context("真是恶恶又心心啊", "恶恶又心心", "恶心", true), std::string("真是恶恶又心心啊"));
    // 未激活：不替换
    CHECK_EQ(apply_formula_context("真是恶恶又心心", "恶恶又心心", "恶心", false), std::string("真是恶恶又心心"));

    // 2. 防重复追加
    CHECK_EQ(append_commit_once("真是", "恶恶又心心"), std::string("真是恶恶又心心"));
    CHECK_EQ(append_commit_once("真是恶恶又心心", "恶恶又心心"), std::string("真是恶恶又心心"));

    // 3. session_context 端到端：宿主与会话历史保留 surface，模型上文还原为 semantic，受限(ai_no_log)时不还原
    FormulaFakeHost host;
    FormulaFakeAi ai;
    SessionState st;
    st.app_ctx = true;
    st.history_mode = true;
    st.history = {"真是", "恶恶又心心"};
    st.formula_ctx = {"恶恶又心心", "恶心", true, &host};
    FormulaFakeHost other;
    CHECK_EQ(session_context(other, st, &ai), std::string("真是恶恶又心心"));

    CHECK_EQ(session_context(host, st, &ai), std::string("真是恶心"));
    // 宿主历史本身不变
    CHECK_EQ(st.history.back(), std::string("恶恶又心心"));
    // 受限输入不套用语义还原
    host.set_option("ai_no_log", true);
    CHECK_EQ(session_context(host, st, &ai), std::string("真是恶恶又心心"));
    host.set_option("ai_no_log", false);

    CHECK(!st.formula_ctx.active);
    st.formula_ctx = {"恶恶又心心", "恶心", true, &host};
    st.history = {"文字已经不同"};
    CHECK_EQ(session_context(host, st, &ai), std::string("文字已经不同"));
    st.history = {"真是恶恶又心心"};
    CHECK_EQ(session_context(host, st, &ai), std::string("真是恶恶又心心"));

    // 4. RecentWords & PersonalPairs 隔离：公式上屏不记近期词，并断开前后词对
    auto dir = t::fresh_dir("formula_recent");
    PersonalPairs pp;
    pp.init((dir / "pairs.tsv").string());
    RecentWords rw;
    RecentConfig rcfg;
    rcfg.pairs = true;
    rw.init((dir / "recent.tsv").string(), rcfg, &pp);

    rw.on_commit({"今天", "phrase"}, false, false, false);
    CHECK(pp.prev().has_value());
    CHECK_EQ(*pp.prev(), std::string("今天"));

    // 变体上屏：断开 prev，不写入 recent.tsv
    rw.on_commit({"恶恶又心心", "formula"}, false, false, false);
    CHECK(!pp.prev().has_value());
    std::string recent_content = t::slurp(dir / "recent.tsv");
    CHECK(recent_content.find("今天") != std::string::npos);
    CHECK(recent_content.find("恶恶又心心") == std::string::npos);
    CHECK(recent_content.find("恶心") == std::string::npos);

    // 下一普通词上屏不会与「今天」误连成词对
    rw.on_commit({"吃饭", "phrase"}, false, false, false);
    CHECK_EQ(pp.eff("今天", "吃饭"), 0.0);

    // 正常上屏「恶心」仍可正常学习（不按文本拉黑）
    rw.on_commit({"恶心", "phrase"}, false, false, false);
    recent_content = t::slurp(dir / "recent.tsv");
    CHECK(recent_content.find("恶心") != std::string::npos);
}

TCASE("formula_custom_inverse_and_enable_toggle") {
    const char * kCustomYaml = R"YAML(
version: 1
rules:
  - id: alibaba
    name: A里AB
    enabled: true
    inverse: custom
    form: "{1}里{1}{2}"
    spelling: "{1} li {1} {2}"
    context: source
  - id: disabled-alias
    name: 停用的别名
    enabled: false
    form: "谷谷歌歌"
    spelling: "gu gu ga ga"
)YAML";
    auto r = compile_variants_yaml(kCustomYaml, 1);
    CHECK(r.ok);
    CHECK_EQ(r.snapshot->inverse_rules.size(), static_cast<size_t>(1));
    CHECK(r.snapshot->alias_index.empty());  // enabled: false 不进入活跃索引

    FormulaFakeHost host;
    host.exact_dict[{"tu", "qi"}] = {{"土气", -4.0, false, true}};
    FormulaFakeAi ai;

    auto m = evaluate_formula(*r.snapshot, {"tulituqi", "穿得真", true, false, true}, host, &ai);
    CHECK(m.matched);
    CHECK_EQ(m.surface, std::string("土里土气"));
    CHECK_EQ(m.semantic, std::string("土气"));

    auto m_dis = evaluate_formula(*r.snapshot, {"gugugaga", "搜索", true, false, true}, host, &ai);
    CHECK(!m_dis.matched);
}

TCASE("formula_v03_in_sentence_span_detection") {
    const char * kInv = R"YAML(
version: 1
rules:
  - id: open-repeat
    inverse: AA又BB
    context: source
)YAML";
    auto r = compile_variants_yaml(kInv, 1);
    CHECK(r.ok);

    FormulaFakeHost host;
    host.exact_dict[{"e", "xin"}] = {{"恶心", -4.0, false, true}};
    FormulaFakeAi ai;

    // 1. 句首闭合 + 后缀续打：eeyouxinxina -> span [0,11) + suffix "a"
    {
        auto m = evaluate_formula_in_sentence(*r.snapshot, {"eeyouxinxina", "真是", false, false, true}, {}, host, &ai);
        CHECK(m.matched);
        CHECK_EQ(m.span_start, static_cast<size_t>(0));
        CHECK_EQ(m.span_end, static_cast<size_t>(11));
        CHECK(m.prefix_raw.empty());
        CHECK_EQ(m.suffix_raw, std::string("a"));
        CHECK_EQ(m.surface, std::string("恶恶又心心"));
        CHECK_EQ(m.semantic, std::string("恶心"));
    }

    // 2. 句中闭合 + 前后缀连打：zhenshieeyouxinxina -> prefix "zhenshi", span [7,18), suffix "a"
    {
        auto m = evaluate_formula_in_sentence(*r.snapshot, {"zhenshieeyouxinxina", "", false, false, true}, {}, host, &ai);
        CHECK(m.matched);
        CHECK_EQ(m.span_start, static_cast<size_t>(7));
        CHECK_EQ(m.span_end, static_cast<size_t>(18));
        CHECK_EQ(m.prefix_raw, std::string("zhenshi"));
        CHECK_EQ(m.suffix_raw, std::string("a"));
        CHECK_EQ(m.surface, std::string("恶恶又心心"));
        CHECK_EQ(m.semantic, std::string("恶心"));
    }

    // 3. 句末闭合：zhenshieeyouxinxin -> prefix "zhenshi", span [7,18), suffix ""
    {
        auto m = evaluate_formula_in_sentence(*r.snapshot, {"zhenshieeyouxinxin", "", false, false, true}, {}, host, &ai);
        CHECK(m.matched);
        CHECK_EQ(m.prefix_raw, std::string("zhenshi"));
        CHECK(m.suffix_raw.empty());
    }

    // 4. 未闭合（删掉末尾 n）：eeyouxinxi -> 不命中
    {
        auto m = evaluate_formula_in_sentence(*r.snapshot, {"eeyouxinxi", "真是", false, false, true}, {}, host, &ai);
        CHECK(!m.matched);
    }

    // 5. 末尾未完成音节前缀不破坏公式：eeyouxinxinzh -> span [0,11), suffix "zh"
    {
        auto m = evaluate_formula_in_sentence(*r.snapshot, {"eeyouxinxinzh", "真是", false, false, true}, {}, host, &ai);
        CHECK(m.matched);
        CHECK_EQ(m.span_start, static_cast<size_t>(0));
        CHECK_EQ(m.span_end, static_cast<size_t>(11));
        CHECK_EQ(m.suffix_raw, std::string("zh"));
    }
}



