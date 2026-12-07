#include "harness.h"

TCASE("long_word_filter 提升长词与派生跟随") {
    t::FakeToolHost h;
    h.s.cfg.v["long_word_filter/count"] = "2";
    h.s.cfg.v["long_word_filter/idx"] = "4";

    auto f = suzu::addons::make_filter("long_word_filter");
    CHECK(f != nullptr);
    f->configure(h);

    t::Item d_ji_e = t::item("😋", "simplified", "", t::Origin::Derived);
    d_ji_e.genuine = "饥饿";

    std::vector<t::Item> src = {
        t::item("接"), t::item("解"), t::item("姐"),
        t::item("结"), t::item("界"), t::item("jie1"),
        t::item("饥饿"), d_ji_e, t::item("极恶"), t::item("借"),
    };
    auto out = t::run_filter(*f, t::Input("jie"), std::move(src), 20);
    CHECK_EQ(t::join(t::texts(out)), std::string("接,解,姐,饥饿,😋,极恶,结,界,jie1,借"));
}

TCASE("long_word_filter 惰性有界") {
    t::FakeToolHost h;
    auto f = suzu::addons::make_filter("long_word_filter");
    f->configure(h);

    std::vector<t::Item> src;
    for (int i = 0; i < 120; ++i) src.push_back(t::item("字"));
    size_t pulled = 0;
    auto out = t::run_filter(*f, t::Input("zi"), std::move(src), 6, &pulled);
    CHECK(out.size() >= 6);
    CHECK(pulled <= 6u + static_cast<size_t>(f->cap()));
}
