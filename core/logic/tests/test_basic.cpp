// utf8、JSON、统一排序、缺字过滤、归档的单测
#include <cmath>
#include "test_util.h"

#include "logic/files.h"
#include "logic/glyph_guard.h"
#include "logic/json.h"
#include "logic/rank_unified.h"
#include "logic/utf8.h"

using namespace suzu::logic;

TCASE("utf8") {
    CHECK_EQ(utf8_len("我想知道答案"), 6);
    CHECK_EQ(utf8_len(""), 0);
    CHECK_EQ(utf8_len("\xff"), -1);
    CHECK_EQ(utf8_len("\xed\xa0\x80"), -1);   // 代理区
    CHECK_EQ(utf8_len("\xc0\x80"), -1);        // 过长编码
    CHECK_EQ(utf8_last("一二三四五", 2), std::string("四五"));
    CHECK_EQ(utf8_last("一二", 5), std::string("一二"));
    CHECK_EQ(han_count("ab中文\xe3\x90\x80"), 3);   // U+3400 扩展 A
    CHECK(has_han_wide("x\xf0\xa0\x80\x80"));    // U+20000
    CHECK(!has_han_wide("abc，。"));
    CHECK(has_cjk3("a中"));
    CHECK(!has_cjk3("é"));
    CHECK(is_lower_alpha("abc") && !is_lower_alpha("") && !is_lower_alpha("aB"));
    CHECK_EQ(utf8_char(0x4E2D), std::string("中"));
}

TCASE("json") {
    JValue o = JValue::object();
    o.set("b", JValue::integer(3));
    o.set("a", JValue::str("x\"y\\\n\t\x01\x7f中"));
    o.set("n", JValue::number(0.1234567));
    o.set("i", JValue::number(2.0));
    o.set("z", JValue::null());
    o.set("bad", JValue::number(std::nan("")));
    JValue arr = JValue::array();
    arr.push(JValue::boolean(true));
    arr.push(JValue::object());
    o.set("arr", arr);
    CHECK_EQ(o.encode(), std::string("{\"a\":\"x\\\"y\\\\\\n\\t\\u0001\\u007f中\",\"arr\":[true,[]],\"b\":3,\"bad\":null,\"i\":2,\"n\":0.123457}"));
}

TCASE("rank_unified") {
    UnifiedParams p;
    CHECK_EQ(unified_chars("我想知道答案"), 6);
    CHECK(unified_lam(p, 4, 6, true, 2) == p.lam_max && unified_lam(p, 2, 6, true, 2) < p.lam_max);
    CHECK(unified_lam(p, 0, 6, true, 2) == 0 && unified_lam(p, 1, 9, true, 5) == 0);
    CHECK(unified_lam(p, 0, 20, true, 6) == p.lam_max && unified_lam(p, 1, 30, true, 12) == p.lam_max);
    CHECK(unified_lam(p, 0, 20, true) == 0);
    CHECK(unified_lam(p, 0, 20, false, 12) == 0 && unified_lam(p, 5, 20, false, 2) == 0);
    CHECK_NEAR(unified_lam(p, 4, 2, true, 2), p.lam_max * p.lam_short, 1e-12);
    UnifiedParams q = p;
    q.nc_min_chars = 0;
    CHECK(unified_lam(q, 0, 20, true, 12) == 0);
    CHECK(unified_gate_for(p, 5, 3) == p.short_gate && unified_gate_for(p, 5, 1) == p.short_gate);
    CHECK(unified_gate_for(p, 5, 4) == p.top_gate);
    CHECK(unified_gate_for(p, 0, 8) == p.top_gate);

    auto feats = [] {
        std::vector<Feat> f(2);
        f[0].r = 1; f[0].s = -5; f[0].id = 0;
        f[1].r = 2; f[1].s = -3; f[1].id = 1;
        return f;
    };
    auto top = [&](int cc) {
        auto f = feats();
        const double lam = unified_lam(p, 5, 6, true, cc);
        auto sorted = unified_order(f, p, lam).idx;
        const int base = unified_order(f, p, 0).idx[0];
        unified_gate_top(sorted, base, f, p, lam, unified_gate_for(p, 5, cc));
        return f[sorted[0]].id;
    };
    CHECK_EQ(top(2), 0);
    CHECK_EQ(top(4), 1);
    {
        auto f = feats();
        auto sorted = unified_order(f, p, 1).idx;
        unified_gate_top(sorted, unified_order(f, p, 0).idx[0], f, p, 1);
        CHECK_EQ(sorted[0], 1);
    }
    {   // 用模型时词频几乎不算，打错字的代价另行计入
        auto f = feats();
        f[0].base = BaseScore{-30, 0};
        f[1].base = BaseScore{-10, 0};
        const double clean = unified_score(f[1], p, 1, -3);
        f[1].base = BaseScore{-10, -8};
        CHECK_NEAR(clean - unified_score(f[1], p, 1, -3), 8 * p.bs, 1e-9);
        CHECK_EQ(unified_order(f, p, 1).idx[0], 0);
        CHECK_NEAR(unified_score(f[1], p, 0, 0), -10 * p.ba, 1e-9);   // 不用模型时已算在基础分里；有基础分就不再按名次加减分
        const double plain = unified_score(f[1], p, 1, -3);
        f[1].base->own = 3;                      // 个人词频：用模型时按 pw 计，不用模型时已算在基础分里
        CHECK_NEAR(unified_score(f[1], p, 1, -3) - plain, 3 * (p.pw - p.bm), 1e-9);
        CHECK_NEAR(unified_score(f[1], p, 0, 0), -10 * p.ba, 1e-9);
        f[1].base->own = 0;
        f[0].base.reset();
        fill_base(f, p);
        CHECK(f[0].base->total == -10 && f[0].base->slip == 0);
    }
    {   // 拼凑句：基础分比整词低多少，模型分就按比例扣多少；没有整词或没有基础分时不扣
        auto f = feats();
        f[0].base = BaseScore{-15, 0};
        f[1].base = BaseScore{-45, 0};
        f[1].composed = true;
        CHECK_EQ(unified_order(f, p, 1).idx[0], 1);
        const auto old = f;
        fill_base(f, p);
        CHECK_NEAR(*f[1].s, -3 - 30 * p.bw, 1e-9);
        CHECK(*f[0].s == -5);
        CHECK_EQ(unified_order(f, p, 1).idx[0], 0);
        f = old;
        f[1].base = BaseScore{-16, 0};           // 拼得不勉强的照样能赢
        CHECK_EQ(unified_order(fill_base(f, p), p, 1).idx[0], 1);
        f = old;
        f[0].composed = true;
        CHECK(*fill_base(f, p)[1].s == -3);
        f = old;
        f[0].base.reset(); f[1].base.reset();
        CHECK(*fill_base(f, p)[1].s == -3 && !f[1].base);
    }
    auto stick_top = [&](double gap) {
        std::vector<Feat> f(2);
        f[0].r = 2; f[0].s = -10; f[0].stk = true;
        f[1].r = 1; f[1].s = -10 + gap;
        return unified_order(f, p, 1).idx[0];
    };
    CHECK_EQ(stick_top(p.stick - 0.5), 0);
    CHECK_EQ(stick_top(p.stick + 0.5), 1);
    {
        UnifiedParams q2 = p;
        q2.stick = 0;
        std::vector<Feat> f(2);
        f[0].r = 2; f[0].s = -5; f[0].stk = true;
        f[1].r = 1; f[1].s = -5;
        CHECK_EQ(unified_order(f, q2, 1).idx[0], 1);
    }
    {
        std::vector<Feat> f(2);
        f[0].r = 3; f[0].stk = true;
        f[1].r = 1;
        CHECK_EQ(unified_order(f, p, 0).idx[0], 0);
    }
    {   // Rime quality：qa·q 计入总分；没有 quality 的候选不加；qa=0 关闭
        CHECK_EQ(p.qa, 5.0);
        std::vector<Feat> f(2);
        f[0].r = 2; f[0].s = -5; f[0].q = 2.0;
        f[1].r = 1; f[1].s = -5; f[1].q = 1.8;
        CHECK_EQ(unified_order(f, p, 1).idx[0], 0);
        CHECK_NEAR(unified_score(f[0], p, 1, -5) - unified_score(f[1], p, 1, -5), p.qa * 0.2 - p.alpha * std::log(2.0), 1e-9);
        f[1].q.reset();
        CHECK_EQ(unified_order(f, p, 1).idx[0], 0);
        UnifiedParams q0 = p;
        CHECK(q0.set("qa", 0));
        CHECK_EQ(unified_order(f, q0, 1).idx[0], 1);
    }
    {   // 无效分与怪词排到最后
        std::vector<Feat> f(3);
        f[0].r = 1; f[0].s = -1; f[0].wd = true;
        f[1].r = 2;
        f[2].r = 3; f[2].s = -2;
        auto o = unified_order(f, p, 1);
        CHECK_EQ(o.idx[0], 2);
        CHECK(std::isinf(o.total[1]) && std::isinf(o.total[2]));
        CHECK_EQ(o.idx[1], 0);   // 同为 −∞ 时按原名次
    }
}

TCASE("glyph_guard") {
    auto d = t::fresh_dir("glyph");
    GlyphGuard g;
    g.set_user_dir(d.string());
    g.refresh(true);
    CHECK_EQ(g.count(), 0);
    CHECK(!g.bad("\xf0\xa9\xb8\xbd"));
    t::spit(d / "glyph_missing.txt", "# 注释\n2A6E0-2A6FF\n29E3D\nzz\n3000-2FFF\n");
    g.refresh(true);
    CHECK_EQ(g.count(), 2);
    CHECK(g.bad("a\xf0\xa9\xb8\xbd"));           // U+29E3D
    CHECK(g.bad("\xf0\xaa\x9b\xa0"));            // U+2A6E0
    CHECK(!g.bad("中文"));
    CHECK(!g.bad("abc\xff"));                     // 没有 E2–F4 的字节：直接放行
    CHECK(g.bad("\xe4\xb8"));                     // 截断的 UTF-8
    g.refresh(false);                              // 10 秒内不重读
    CHECK_EQ(g.count(), 2);
}

TCASE("archive") {
    auto d = t::fresh_dir("archive");
    const std::string p = (d / "recent_words.tsv").string();
    CHECK(archive_append(p, {"1\ta"}));
    CHECK(!file_exists((d / "recent_words.archive.tsv").string()));   // 没开语料收集：不写
    t::spit(d / "select_corpus.enabled", "");
    CHECK(archive_append(p, {"1\ta", "2\tb"}));
    CHECK_EQ(t::slurp(d / "recent_words.archive.tsv"), std::string("1\ta\n2\tb\n"));
    t::spit(d / "x.jsonl", "abc");
    const std::string rot = archive_rotate((d / "x.jsonl").string());
    CHECK(rot.find(".part-") != std::string::npos && rot.size() > 6 && rot.substr(rot.size() - 6) == ".jsonl");
    CHECK(!file_exists((d / "x.jsonl").string()));
    CHECK_EQ(dir_of("/a/b/c.tsv"), std::string("/a/b"));
    CHECK_EQ(dir_of("c.tsv"), std::string("."));
}
