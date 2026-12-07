#include "harness.h"

TCASE("corrector 错音错字替换与非命中清除") {
    t::FakeToolHost h;
    auto f = suzu::addons::make_filter("corrector");
    CHECK(f != nullptr);
    f->configure(h);

    auto c1 = t::item("给予");
    c1.cand.comment = "［gei yu］";
    auto c2 = t::item("给与");
    c2.cand.comment = "［gei yu］";
    auto c3 = t::item("普通词");
    c3.cand.comment = "普通注释";
    auto c4 = t::item("按耐");
    c4.cand.comment = "［an nai］";

    size_t pulled = 0;
    auto out = t::run_filter(*f, t::Input("geiyu"), {c1, c2, c3, c4}, 4, &pulled);
    CHECK_EQ(pulled, 4u);
    CHECK_EQ(out[0].cand.comment, std::string("jǐ yǔ"));
    CHECK_EQ(out[1].cand.comment, std::string(""));
    CHECK_EQ(out[2].cand.comment, std::string("普通注释"));
    CHECK_EQ(out[3].cand.comment, std::string("按捺(nà)"));
}

TCASE("corrector keep_comments 与自定义样式及分隔符") {
    t::FakeToolHost h;
    h.s.cfg.v["translator/keep_comments"] = "true";
    h.s.cfg.v["speller/delimiter"] = "' ";
    h.s.cfg.v["corrector"] = "({comment})";

    auto f = suzu::addons::make_filter("corrector");
    f->configure(h);

    auto c1 = t::item("给予");
    c1.cand.comment = "［gei'yu］";
    auto c2 = t::item("你好");
    c2.cand.comment = "［ni'hao］";

    auto out = t::run_filter(*f, t::Input("geiyu"), {c1, c2}, 2);
    CHECK_EQ(out[0].cand.comment, std::string("(jǐ yǔ)"));
    CHECK_EQ(out[1].cand.comment, std::string("(ni'hao)"));
}
