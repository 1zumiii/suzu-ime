#include "harness.h"

TCASE("pin_cand_filter 基础置顶与简码生成及显式优先") {
    t::FakeToolHost h;
    h.s.cfg.lists["pin_cand_filter"] = {
        "ta\t他 她 它",
        "l\t了 > 啦 喽",
        "da zhuan\t大专",
        "da zhong\t大众",
        "da z\t打字",
    };
    auto f = suzu::addons::make_filter("pin_cand_filter");
    CHECK(f != nullptr);
    f->configure(h);

    // 基础多词置顶
    {
        auto out = t::run_filter(*f, t::Input("ta"),
                                 {t::item("塔", "phrase", "ta"), t::item("它", "phrase", "ta"),
                                  t::item("他", "phrase", "ta"), t::item("踏", "phrase", "ta"),
                                  t::item("她", "phrase", "ta")},
                                 10);
        CHECK_EQ(t::join(t::texts(out)), std::string("他,她,它,塔,踏"));
    }

    // " > " 分隔符保留词内空格
    {
        auto out = t::run_filter(*f, t::Input("l"),
                                 {t::item("来", "phrase", "l"), t::item("啦 喽", "phrase", "l"),
                                  t::item("了", "phrase", "l")},
                                 10);
        CHECK_EQ(t::join(t::texts(out)), std::string("了,啦 喽,来"));
    }

    // 显式简码 da z 覆盖自动简码；自动简码 da zh 合并两个词
    {
        auto out1 = t::run_filter(*f, t::Input("daz"),
                                  {t::item("大众", "phrase", "da z"), t::item("大专", "phrase", "da z"),
                                   t::item("打字", "phrase", "da z")},
                                  10);
        CHECK_EQ(t::join(t::texts(out1)), std::string("打字,大众,大专"));

        auto out2 = t::run_filter(*f, t::Input("dazh"),
                                  {t::item("大战", "phrase", "da zh"), t::item("大众", "phrase", "da zh"),
                                   t::item("大专", "phrase", "da zh")},
                                  10);
        CHECK_EQ(t::join(t::texts(out2)), std::string("大专,大众,大战"));
    }
}

TCASE("pin_cand_filter 派生候选跟随原候选不单独计数") {
    t::FakeToolHost h;
    h.s.cfg.lists["pin_cand_filter"] = {"hao\t好 号"};
    auto f = suzu::addons::make_filter("pin_cand_filter");
    f->configure(h);

    t::Item d_hao = t::item("👌", "phrase", "hao", t::Origin::Derived);
    d_hao.genuine = "好";
    t::Item d_hao2 = t::item("📢", "phrase", "hao", t::Origin::Derived);
    d_hao2.genuine = "号";

    auto out = t::run_filter(*f, t::Input("hao"),
                             {t::item("毫", "phrase", "hao"),
                              t::item("号", "phrase", "hao"),
                              d_hao2,
                              t::item("好", "phrase", "hao"),
                              d_hao,
                              t::item("耗", "phrase", "hao")},
                             10);
    CHECK_EQ(t::join(t::texts(out)), std::string("好,👌,号,📢,毫,耗"));
}

TCASE("pin_cand_filter 惰性有界") {
    t::FakeToolHost h;
    h.s.cfg.lists["pin_cand_filter"] = {"hao\t找不到的词"};
    auto f = suzu::addons::make_filter("pin_cand_filter");
    f->configure(h);

    std::vector<t::Item> src;
    for (int i = 0; i < 200; ++i) src.push_back(t::item("词" + std::to_string(i), "phrase", "hao"));
    size_t pulled = 0;
    auto out = t::run_filter(*f, t::Input("hao"), std::move(src), 6, &pulled);
    CHECK(out.size() >= 6);
    CHECK(pulled <= 6u + static_cast<size_t>(f->cap()));
}

TCASE("pin_cand_filter 给置顶候选打标记") {
    t::FakeToolHost h;
    h.s.cfg.lists["pin_cand_filter"] = {"ta\t他 她"};
    auto f = suzu::addons::make_filter("pin_cand_filter");
    f->configure(h);
    t::Item d = t::item("👨", "phrase", "ta", t::Origin::Derived);
    d.genuine = "他";
    auto out = t::run_filter(*f, t::Input("ta"),
                             {t::item("塔", "phrase", "ta"), t::item("他", "phrase", "ta"), d,
                              t::item("她", "phrase", "ta"), t::item("踏", "phrase", "ta")},
                             10);
    CHECK_EQ(t::join(t::texts(out)), std::string("他,👨,她,塔,踏"));
    CHECK(out.size() == 5 && out[0].cand.pinned && out[1].cand.pinned && out[2].cand.pinned);
    CHECK(out.size() == 5 && !out[3].cand.pinned && !out[4].cand.pinned);
}
