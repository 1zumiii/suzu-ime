#include "harness.h"
#include <thread>

TCASE("emoji_defer_filter 同步等长替换后重新加载") {
    t::FakeToolHost h;
    auto dir = t::fresh_dir("emoji_refresh");
    h.s.ud = dir.string();
    const auto path = dir / "emoji_custom.txt";
    t::spit(path, "ma\t猫\n");
    auto f = suzu::addons::make_filter("emoji_defer_filter");
    f->configure(h);
    auto run = [&] {
        return t::join(t::texts(t::run_filter(*f, t::Input("ma"), {t::item("吗", "phrase")}, 10)));
    };
    CHECK_EQ(run(), std::string("吗,猫"));
    std::this_thread::sleep_for(std::chrono::seconds(3));
    t::spit(path, "ma\t马\n");
    CHECK_EQ(run(), std::string("吗,马"));
}

TCASE("emoji_defer_filter 推迟表情至第二页与补全 U+FE0F") {
    t::FakeToolHost h;
    h.s.cfg.v["menu/page_size"] = "3";
    auto f = suzu::addons::make_filter("emoji_defer_filter");
    CHECK(f != nullptr);
    f->configure(h);

    std::vector<t::Item> src = {
        t::item("一", "phrase"),
        t::item("❤", "simplified", "", t::Origin::Derived),     // 文本默认样式，应补 U+FE0F
        t::item("1️⃣", "simplified", "", t::Origin::Derived),   // 键帽表情
        t::item("二", "simplified", "", t::Origin::Derived),   // 简繁转换含汉字，不当作 emoji
        t::item("三", "phrase"),
        t::item("😄", "simplified", "", t::Origin::Derived),   // 已经在第二页，直接放行
        t::item("四", "phrase"),
    };
    auto out = t::run_filter(*f, t::Input("yi"), std::move(src), 10);
    CHECK_EQ(t::join(t::texts(out)), std::string("一,二,三,❤️,1️⃣,😄,四"));
}

TCASE("emoji_defer_filter 自定义映射与去重") {
    t::FakeToolHost h;
    auto dir = t::fresh_dir("emoji_custom");
    h.s.ud = dir.string();
    h.s.cfg.v["menu/page_size"] = "5";
    t::spit(dir / "emoji_custom.txt",
            "# 注释\n"
            "shang\t☝\n"
            "尴尬\t😅\n");

    auto f = suzu::addons::make_filter("emoji_defer_filter");
    f->configure(h);

    std::vector<t::Item> src = {
        t::item("上", "phrase"),
        t::item("☝️", "simplified", "", t::Origin::Derived),  // 与自定义 ☝ 去重（不计 U+FE0F）
        t::item("尴尬", "phrase"),
        t::item("😅", "simplified", "", t::Origin::Derived),  // 与词键映射 😅 去重
    };
    auto out = t::run_filter(*f, t::Input("shang"), std::move(src), 10);
    CHECK_EQ(t::join(t::texts(out)), std::string("上,☝️,尴尬,😅"));
}

TCASE("emoji_defer_filter 推迟位置可配置，0 为不推迟") {
    auto run = [](const char * pos) {
        t::FakeToolHost h;
        h.s.cfg.v["menu/page_size"] = "5";
        if (pos) h.s.cfg.v["emoji_defer_filter/min_position"] = pos;
        auto f = suzu::addons::make_filter("emoji_defer_filter");
        f->configure(h);
        std::vector<t::Item> src = {
            t::item("一", "phrase"),
            t::item("😄", "simplified", "", t::Origin::Derived),
            t::item("二", "phrase"),
            t::item("三", "phrase"),
        };
        return t::join(t::texts(t::run_filter(*f, t::Input("yi"), std::move(src), 10)));
    };
    CHECK_EQ(run("2"), std::string("一,二,😄,三"));
    CHECK_EQ(run("0"), std::string("一,😄,二,三"));
    CHECK_EQ(run(nullptr), std::string("一,二,三,😄"));   // 默认一页（候选不足一页时放最后）
}

TCASE("emoji_defer_filter 数量上限：只留前几个，0 为不限，自定义表情不计入") {
    auto run = [](const char * max) {
        t::FakeToolHost h;
        auto dir = t::fresh_dir("emoji_max");
        h.s.ud = dir.string();
        t::spit(dir / "emoji_custom.txt", "yi\t☝\n");
        h.s.cfg.v["menu/page_size"] = "5";
        h.s.cfg.v["emoji_defer_filter/min_position"] = "0";
        if (max) h.s.cfg.v["emoji_defer_filter/max_count"] = max;
        auto f = suzu::addons::make_filter("emoji_defer_filter");
        f->configure(h);
        std::vector<t::Item> src = {
            t::item("一", "phrase"),
            t::item("😄", "simplified", "", t::Origin::Derived),
            t::item("😂", "simplified", "", t::Origin::Derived),
            t::item("二", "phrase"),
            t::item("🤣", "simplified", "", t::Origin::Derived),
        };
        return t::join(t::texts(t::run_filter(*f, t::Input("yi"), std::move(src), 10)));
    };
    CHECK_EQ(run("1"), std::string("一,☝️,😄,二"));
    CHECK_EQ(run("2"), std::string("一,☝️,😄,😂,二"));
    CHECK_EQ(run("0"), std::string("一,☝️,😄,😂,二,🤣"));
    CHECK_EQ(run(nullptr), std::string("一,☝️,😄,😂,二,🤣"));
}

TCASE("emoji_defer_filter 数量上限：与自定义表情重复而被去掉的 emoji 不占名额") {
    t::FakeToolHost h;
    auto dir = t::fresh_dir("emoji_max_dedup");
    h.s.ud = dir.string();
    t::spit(dir / "emoji_custom.txt", "二\t😄\n");   // 按词映射：跟在“二”后面，晚于推迟中的同一个 emoji
    h.s.cfg.v["menu/page_size"] = "5";
    h.s.cfg.v["emoji_defer_filter/max_count"] = "1";
    auto f = suzu::addons::make_filter("emoji_defer_filter");
    f->configure(h);
    std::vector<t::Item> src = {
        t::item("一", "phrase"),
        t::item("😄", "simplified", "", t::Origin::Derived),   // 推迟中，放行时与自定义表情重复
        t::item("😂", "simplified", "", t::Origin::Derived),
        t::item("二", "phrase"),
    };
    CHECK_EQ(t::join(t::texts(t::run_filter(*f, t::Input("yi"), std::move(src), 10))), std::string("一,二,😄,😂"));
}
