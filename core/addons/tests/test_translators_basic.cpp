#include <ctime>
#include <vector>

#include "addons/date_translator.h"
#include "harness.h"

namespace {

std::time_t make_local_time(int y, int m, int d, int hh, int mm, int ss) {
    std::tm tm{};
    tm.tm_year = y - 1900;
    tm.tm_mon = m - 1;
    tm.tm_mday = d;
    tm.tm_hour = hh;
    tm.tm_min = mm;
    tm.tm_sec = ss;
    tm.tm_isdst = -1;
    return std::mktime(&tm);
}

}  // namespace

TCASE("date_translator 固定时刻各类格式与跨年") {
    t::FakeToolHost h;
    // 2026-01-05 08:05:09（星期一）
    std::time_t t1 = make_local_time(2026, 1, 5, 8, 5, 9);
    auto tr = suzu::addons::make_date_translator("date_translator", [t1]() { return t1; });
    tr->configure(h);

    CHECK(!tr->accepts(t::Input("nihao").view()));
    CHECK(tr->accepts(t::Input("rq").view()));

    std::vector<t::Item> out;
    tr->translate(t::Input("rq").view(), out);
    CHECK_EQ(t::join(t::texts(out)), std::string("2026-01-05,2026/01/05,2026.01.05,20260105,2026年1月5日"));

    out.clear();
    tr->translate(t::Input("sj").view(), out);
    CHECK_EQ(t::join(t::texts(out)), std::string("08:05,08:05:09,早上 08:05,08:05 AM"));
    CHECK(!out.empty() && !out[0].cand.after_first);

    out.clear();
    tr->translate(t::Input("xq").view(), out);
    CHECK_EQ(t::join(t::texts(out)), std::string("星期一,礼拜一,周一"));
    for (const auto & it : out) CHECK(it.cand.after_first);   // 与“心情、想起”同码，不占首位

    out.clear();
    tr->translate(t::Input("rqzh").view(), out);
    CHECK_EQ(t::join(t::texts(out)), std::string("二〇二六年一月五日,二零二六年一月五日,2026年1月5日"));

    out.clear();
    tr->translate(t::Input("rqen").view(), out);
    CHECK_EQ(t::join(t::texts(out)), std::string("5 January 2026,January 5, 2026"));

    // 2025-12-31 23:59:59 跨年前夜 + 中文日期 12月31日
    std::time_t t2 = make_local_time(2025, 12, 31, 23, 59, 59);
    auto tr2 = suzu::addons::make_date_translator("date_translator", [t2]() { return t2; });
    tr2->configure(h);
    out.clear();
    tr2->translate(t::Input("rqzh").view(), out);
    CHECK_EQ(out[0].cand.text, std::string("二〇二五年十二月三十一日"));
}

TCASE("uuid 生成标准 v4 格式") {
    t::FakeToolHost h;
    auto tr = suzu::addons::make_translator("uuid");
    CHECK(tr != nullptr);
    tr->configure(h);
    CHECK(!tr->accepts(t::Input("uui").view()));
    CHECK(tr->accepts(t::Input("uuid").view()));

    std::vector<t::Item> out;
    tr->translate(t::Input("uuid").view(), out);
    CHECK_EQ(out.size(), 1u);
    const std::string & u = out[0].cand.text;
    CHECK_EQ(u.size(), 36u);
    CHECK_EQ(u[8], '-');
    CHECK_EQ(u[13], '-');
    CHECK_EQ(u[14], '4');
    CHECK_EQ(u[18], '-');
    CHECK(u[19] == '8' || u[19] == '9' || u[19] == 'a' || u[19] == 'b');
    CHECK_EQ(u[23], '-');
}

TCASE("unicode 码位转换与扩展及超限") {
    t::FakeToolHost h;
    h.s.cfg.v["recognizer/patterns/unicode"] = "^U[a-f0-9]+";
    auto tr = suzu::addons::make_translator("unicode");
    CHECK(tr != nullptr);
    tr->configure(h);

    CHECK(!tr->accepts(t::Input("U6").view()));
    CHECK(tr->accepts(t::Input("U62fc").view()));

    std::vector<t::Item> out;
    tr->translate(t::Input("U62fc").view(), out);
    // 补一位是 U+62FC0～U+62FCF，落在未分配的平面 6：只留本字
    CHECK_EQ(out.size(), 1u);
    CHECK_EQ(out[0].cand.text, std::string("拼"));
    CHECK_EQ(out[0].cand.comment, std::string("U62fc"));

    out.clear();
    tr->translate(t::Input("U4e0").view(), out);
    CHECK_EQ(out.size(), 17u);
    CHECK_EQ(out[1].cand.text, std::string("一"));
    CHECK_EQ(out[1].cand.comment, std::string("U4e0~0"));

    // 补一位落在代理区（U+D800～）与私用区（U+E000～）的不列
    out.clear();
    tr->translate(t::Input("Ud80").view(), out);
    CHECK_EQ(out.size(), 1u);
    out.clear();
    tr->translate(t::Input("Ue00").view(), out);
    CHECK_EQ(out.size(), 1u);

    // 超限
    out.clear();
    tr->translate(t::Input("U110000").view(), out);
    CHECK_EQ(out.size(), 1u);
    CHECK_EQ(out[0].cand.text, std::string("数值超限！"));
}
