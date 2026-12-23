#include <ctime>
#include <vector>

#include "addons/lunar_translator.h"
#include "harness.h"

namespace {

std::time_t make_local_date(int y, int m, int d) {
    std::tm tm{};
    tm.tm_year = y - 1900;
    tm.tm_mon = m - 1;
    tm.tm_mday = d;
    tm.tm_hour = 12;
    tm.tm_isdst = -1;
    return std::mktime(&tm);
}

}  // namespace

TCASE("lunar 今日农历与公历转农历及闰月腊月节气边界") {
    t::FakeToolHost h;
    h.s.cfg.v["lunar"] = "nl";
    h.s.cfg.v["lunar_template"] = "{干支年}{生肖}年{俗称农历月}{简记农历日}";
    h.s.reverse["20250120"] = "甲辰-十二月-二十一-星期一-龙-大寒";
    h.s.reverse["20250725"] = "乙巳-闰六月-初一-星期五-蛇";

    std::time_t fixed = make_local_date(2025, 1, 20);
    auto tr = suzu::addons::make_lunar_translator("lunar", [fixed]() { return fixed; });
    tr->configure(h);

    CHECK(!tr->accepts(t::Input("nihao").view()));
    CHECK(tr->accepts(t::Input("nl").view()));
    CHECK(tr->accepts(t::Input("N20250725").view()));

    // 今日农历 + 俗称腊月 + 简记廿一 + 节气注释
    std::vector<t::Item> out;
    tr->translate(t::Input("nl").view(), out);
    CHECK_EQ(out.size(), 1u);
    CHECK_EQ(out[0].cand.text, std::string("甲辰龙年腊月廿一"));
    CHECK_EQ(out[0].cand.comment, std::string("星期一 大寒"));
    CHECK(out[0].cand.after_first);

    // 闰月
    out.clear();
    tr->translate(t::Input("N20250725").view(), out);
    CHECK_EQ(out[0].cand.text, std::string("乙巳蛇年闰六月初一"));
    CHECK_EQ(out[0].cand.comment, std::string("星期五"));
    CHECK(!out[0].cand.after_first);

    // 未满 8 位提示
    out.clear();
    tr->translate(t::Input("N2025").view(), out);
    CHECK_EQ(out[0].cand.text, std::string("输入完整的日期"));

    // 超出 1900-2100 范围
    out.clear();
    tr->translate(t::Input("N22000101").view(), out);
    CHECK_EQ(out[0].cand.text, std::string("错误"));
    CHECK_EQ(out[0].cand.comment, std::string("仅支持1900-2100之间的日期"));
}

TCASE("number_translator 数字与金额大小写及会计壹拾与超限") {
    t::FakeToolHost h;
    h.s.cfg.v["recognizer/patterns/number"] = "^R[0-9]+[.]?[0-9]*";
    auto tr = suzu::addons::make_translator("number_translator");
    CHECK(tr != nullptr);
    tr->configure(h);

    CHECK(!tr->accepts(t::Input("nihao").view()));
    CHECK(tr->accepts(t::Input("R123.45").view()));

    std::vector<t::Item> out;
    tr->translate(t::Input("R123.45").view(), out);
    CHECK_EQ(out.size(), 4u);
    CHECK_EQ(out[0].cand.text, std::string("一百二十三点四五"));
    CHECK_EQ(out[2].cand.text, std::string("一百二十三元四角五分"));
    CHECK_EQ(out[3].cand.text, std::string("壹佰贰拾叁元肆角伍分"));

    // 会计规则：十万 -> 壹拾万元整
    out.clear();
    tr->translate(t::Input("R100000").view(), out);
    CHECK_EQ(out[3].cand.text, std::string("壹拾万元整"));

    // 超限（13 位以上）
    out.clear();
    tr->translate(t::Input("R1234567890123").view(), out);
    CHECK_EQ(out[0].cand.text, std::string("数值超限！"));
}

TCASE("calc_translator 表达式求值函数百分号阶乘与除零") {
    t::FakeToolHost h;
    h.s.cfg.v["calculator/prefix"] = "cC";
    h.s.cfg.v["calculator/show_prefix"] = "false";
    auto tr = suzu::addons::make_translator("calc_translator");
    CHECK(tr != nullptr);
    tr->configure(h);

    CHECK(!tr->accepts(t::Input("cC").view()));
    CHECK(!tr->accepts(t::Input("nihao").view()));
    CHECK(tr->accepts(t::Input("cC1+2*3").view()));

    auto eval = [&](const std::string & expr) {
        std::vector<t::Item> out;
        tr->translate(t::Input("cC" + expr).view(), out);
        return out;
    };

    auto r1 = eval("1+2*3");
    CHECK_EQ(r1.size(), 2u);
    CHECK_EQ(r1[0].cand.text, std::string("7"));
    CHECK_EQ(r1[1].cand.text, std::string("1+2*3=7"));
    CHECK_EQ(r1[0].cand.preedit, std::string("1+2*3"));

    CHECK_EQ(eval("2^3^2")[0].cand.text, std::string("512"));
    CHECK_EQ(eval("5!")[0].cand.text, std::string("120"));
    CHECK_EQ(eval("50%+1")[0].cand.text, std::string("1.5"));
    CHECK_EQ(eval("(20+30)%")[0].cand.text, std::string("0.5"));
    CHECK_EQ(eval("avg(2,4,6)")[0].cand.text, std::string("4"));
    CHECK_EQ(eval("var(2,4,6)")[0].cand.text, std::string("2.6666666666667"));
    CHECK_EQ(eval("sqrt(16)+log10(100)")[0].cand.text, std::string("6"));
    CHECK_EQ(eval("deg(pi)")[0].cand.text, std::string("180"));

    // 除零与非法表达式安全降级为解析失败
    auto r_div0 = eval("1/0");
    CHECK_EQ(r_div0[0].cand.comment, std::string("解析失败"));
    auto r_bad = eval("1++*");
    CHECK_EQ(r_bad[0].cand.comment, std::string("解析失败"));
}
