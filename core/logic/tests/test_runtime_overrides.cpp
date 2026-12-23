// 运行时设置覆盖层与热重载测试
#include <algorithm>
#include "fakes.h"
#include "test_util.h"

#include "logic/clock.h"
#include "logic/recent_words.h"
#include "logic/rerank_filter.h"
#include "logic/runtime_overrides.h"
#include "logic/shared.h"

using namespace suzu::logic;

TCASE("runtime_overrides_parse_and_overlay") {
    const std::string yaml =
        "# header comment\n"
        "other:\n"
        "  ignored: 1\n"
        "patch:\n"
        "  \"llm_rerank/unified/top_gate\": 2.25 # inline comment\n"
        "  llm_rerank/max_candidates: 14\n"
        "  \"llm_rerank/generate\": false\n"
        "  suzu_fix/cursor_swap: true\n"
        "  \"llm_rerank/mixed_ambiguous\": true\n"
        "  nested:\n"
        "    top_gate: 9.9\n"
        "  \"llm_rerank/overflow_int\": 999999999999999\n"
        "after:\n"
        "  \"llm_rerank/unified/top_gate\": 9.9\n";

    auto m = RuntimeOverrides::parse_patch_yaml(yaml);
    CHECK_EQ(m.size(), static_cast<size_t>(6));
    CHECK(m.find("top_gate") == m.end());
    CHECK_EQ(m["llm_rerank/unified/top_gate"], std::string("2.25"));
    CHECK_EQ(m["llm_rerank/max_candidates"], std::string("14"));
    CHECK_EQ(m["llm_rerank/generate"], std::string("false"));
    CHECK_EQ(m["suzu_fix/cursor_swap"], std::string("true"));
    CHECK_EQ(m["llm_rerank/mixed_ambiguous"], std::string("true"));

    t::FakeConfig base;
    base.v["llm_rerank/unified/top_gate"] = "1.5";
    base.v["llm_rerank/unified/alpha"] = "0.05";
    base.v["llm_rerank/max_candidates"] = "10";
    base.v["llm_rerank/generate"] = "true";
    base.v["llm_rerank/overflow_int"] = "7";

    OverlayConfigReader ov(base, RuntimeOverrides::Snapshot{1, m});
    CHECK_NEAR(*ov.get_double("llm_rerank/unified/top_gate"), 2.25, 1e-9);
    CHECK_NEAR(*ov.get_double("llm_rerank/unified/alpha"), 0.05, 1e-9);
    CHECK_EQ(*ov.get_int("llm_rerank/max_candidates"), 14);
    CHECK_EQ(*ov.get_bool("llm_rerank/generate"), false);
    CHECK_EQ(*ov.get_bool("suzu_fix/cursor_swap"), true);
    CHECK_EQ(*ov.get_int("llm_rerank/overflow_int"), 7);
}

TCASE("runtime_overrides_rerank_filter_hot_reload") {
    RerankFilter::reset_configs();
    const auto dir = t::fresh_dir("hot_reload_filter");

    t::FakeHost host;
    host.ud = dir.u8string();
    host.cfg.v["llm_rerank/unified/top_gate"] = "1.5";
    host.cfg.v["llm_rerank/unified/stick"] = "1.5";
    // 设置页的“个人词对系数”“词频系数”“短词首位门控”写的就是这几个键
    host.cfg.v["llm_rerank/unified/pg"] = "3";
    host.cfg.v["llm_rerank/unified/fb"] = "0.7";
    host.cfg.v["llm_rerank/unified/short_gate"] = "4";
    host.cfg.v["llm_rerank/max_candidates"] = "10";
    host.cfg.v["llm_rerank/long_sentence_keep"] = "2";
    host.cfg.v["llm_rerank/generate"] = "true";
    host.cfg.v["llm_rerank/mixed_ambiguous"] = "false";

    SessionState st;
    RerankFilter rf(host, st, nullptr);

    // 1) 初始读取方案基础值
    const FilterConfig & c0 = rf.config();
    CHECK_NEAR(c0.uni.top_gate, 1.5, 1e-9);
    CHECK_NEAR(c0.uni.pg, 3.0, 1e-9);
    CHECK_NEAR(c0.uni.fb, 0.7, 1e-9);
    CHECK_NEAR(c0.uni.short_gate, 4.0, 1e-9);
    CHECK_EQ(c0.max_candidates, 10);
    CHECK_EQ(c0.generate, true);
    CHECK_EQ(c0.mixed_ambiguous, false);

    // 放入缓存以验证热更新会清空 filter_cache
    shared().filter_cache = FilterCache{};
    CHECK(shared().filter_cache.has_value());

    // 2) 写入桌面 suzu_settings.yaml 并触发通知 -> 立即生效并清缓存
    t::spit(dir / "suzu_settings.yaml",
            "patch:\n"
            "  \"llm_rerank/unified/top_gate\": 2.5\n"
            "  \"llm_rerank/max_candidates\": 15\n"
            "  \"llm_rerank/generate\": false\n"
            "  \"llm_rerank/mixed_ambiguous\": true\n"
            "  \"suzu_fix/cursor_swap\": false\n");
    RuntimeOverrides::notify_changed();

    const FilterConfig & c1 = rf.config();
    CHECK_NEAR(c1.uni.top_gate, 2.5, 1e-9);
    CHECK_EQ(c1.max_candidates, 15);
    CHECK_EQ(c1.generate, false);
    CHECK_EQ(c1.mixed_ambiguous, true);
    CHECK(!shared().filter_cache.has_value());

    // 查单键 JSON（Mac cursor_swap 路径）
    auto cs = shared().overrides.get_json(host.ud, "suzu_fix/cursor_swap");
    CHECK(cs.has_value());
    CHECK_EQ(*cs, std::string("false"));

    // 3) 同字节长度修改（2.5 -> 3.0）+ 通知：即使 mtime 相同也必须生效
    t::spit(dir / "suzu_settings.yaml",
            "patch:\n"
            "  \"llm_rerank/unified/top_gate\": 3.0\n"
            "  \"llm_rerank/max_candidates\": 15\n"
            "  \"llm_rerank/generate\": false\n"
            "  \"llm_rerank/mixed_ambiguous\": true\n"
            "  \"suzu_fix/cursor_swap\": true\n");
    RuntimeOverrides::notify_changed();

    const FilterConfig & c2 = rf.config();
    CHECK_NEAR(c2.uni.top_gate, 3.0, 1e-9);
    auto cs2 = shared().overrides.get_json(host.ud, "suzu_fix/cursor_swap");
    CHECK(cs2.has_value());
    CHECK_EQ(*cs2, std::string("true"));

    // 4) Android suzu_rank.yaml 覆盖
    t::spit(dir / "suzu_rank.yaml",
            "patch:\n"
            "  llm_rerank/unified/stick: 4.0\n"
            "  llm_rerank/long_sentence_keep: 5\n");
    RuntimeOverrides::notify_changed();

    const FilterConfig & c3 = rf.config();
    CHECK_NEAR(c3.uni.stick, 4.0, 1e-9);
    CHECK_EQ(c3.long_sentence_keep, 5);
}

TCASE("android_typo_hot_reload") {
    const auto dir = t::fresh_dir("typo_hot_reload");
    RerankFilter::reset_configs();
    t::FakeHost host;
    host.ud = dir.u8string();
    SessionState state;
    RerankFilter filter(host, state, nullptr);
    CHECK(filter.config().typo);
    for (bool on : {false, true}) {
        t::spit(dir / "suzu_rank.yaml", std::string("patch:\n  llm_rerank/typo: ") + (on ? "true" : "false"));
        RuntimeOverrides::notify_changed();
        const auto & cfg = filter.config();
        CHECK(cfg.typo == on && cfg.typo_keep == 7 && cfg.typo_beam_corr == 1);
        CHECK_NEAR(cfg.typo_threshold, 1.85, 1e-9);
        CHECK_NEAR(cfg.uni.fp, 3.0, 1e-9);
    }
}

TCASE("fuzzy_preference_hot_reload") {
    for (const char * file : {"suzu_settings.yaml", "suzu_rank.yaml"}) {
        const auto dir = t::fresh_dir(file);
        RerankFilter::reset_configs();
        t::FakeHost host;
        host.ud = dir.u8string();
        SessionState state;
        RerankFilter filter(host, state, nullptr);
        const auto base = filter.config().uni;
        CHECK_NEAR(base.fp, 3.0, 1e-9);
        for (int fp : {2, 3}) {
            t::spit(dir / file, std::string("patch:\n  llm_rerank/unified/fp: ") + std::to_string(fp) +
                    "\n  speller/algebra/+:\n    - derive/^n/l/\n");
            RuntimeOverrides::notify_changed();
            const auto & updated = filter.config().uni;
            CHECK_NEAR(updated.fp, fp, 1e-9);
            CHECK_NEAR(updated.top_gate, base.top_gate, 1e-9);
            CHECK_NEAR(updated.short_gate, base.short_gate, 1e-9);
        }
    }
}

TCASE("recent_words_update_config_expands_window") {
    const auto dir = t::fresh_dir("recent_hot_reload");
    const auto tsv = dir / "recent_words.tsv";
    const int64_t now = 1000000;
    set_clock_for_test([=] { return now; });

    // 一条 20 小时前的记录，一条 2 小时前的记录
    t::spit(tsv,
            std::to_string(now - 20 * 3600) + "\t旧词\n" +
            std::to_string(now - 2 * 3600) + "\t新词\n");

    RecentConfig cfg;
    cfg.window_sec = 10 * 3600;   // 初始 10 小时：只加载“新词”
    cfg.idx = 2;
    cfg.max_boost = 2;
    cfg.pairs = false;
    cfg.unified = true;

    RecentWords rw;
    rw.init(tsv.u8string(), cfg, nullptr);

    std::vector<Cand> cands = {
        {"其他", "phrase", "", "", 0, 4, 0},
        {"旧词", "phrase", "", "", 0, 4, 0},
        {"新词", "phrase", "", "", 0, 4, 0},
    };
    RankHints hints;
    std::vector<int> order;
    CHECK(rw.filter("ceshi", cands, {}, hints, order));
    CHECK(hints.rec.count("新词") == 1);
    CHECK(hints.rec.count("旧词") == 0);

    // 扩大窗口到 48 小时：应重读文件，让“旧词”立刻生效
    cfg.window_sec = 48 * 3600;
    rw.update_config(cfg);
    CHECK(rw.filter("ceshi", cands, {}, hints, order));
    CHECK(hints.rec.count("新词") == 1);
    CHECK(hints.rec.count("旧词") == 1);

    set_clock_for_test(nullptr);
}
