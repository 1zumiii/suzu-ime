#include "harness.h"

TCASE("reduce_english_filter 降权英文词与模式切换") {
    t::FakeToolHost h;
    h.s.cfg.v["reduce_english_filter/idx"] = "3";
    h.s.cfg.v["reduce_english_filter/mode"] = "all";

    auto f = suzu::addons::make_filter("reduce_english_filter");
    CHECK(f != nullptr);
    f->configure(h);

    CHECK(f->active(t::Input("and").view()));
    CHECK(!f->active(t::Input("nihao").view()));

    std::vector<t::Item> src = {
        t::item("and", "phrase", "and"),
        t::item("安顿", "phrase", "an dun"),
        t::item("And", "phrase", "and"),
        t::item("按点", "phrase", "an dian"),
        t::item("岸", "phrase", "an"),
    };
    auto out = t::run_filter(*f, t::Input("and"), std::move(src), 10);
    // idx=3：先放 2 个非降权词（安顿、按点），再放降权英文词（and、And），最后放岸
    CHECK_EQ(t::join(t::texts(out)), std::string("安顿,按点,and,And,岸"));
}

TCASE("reduce_english_filter custom 与 none 模式") {
    t::FakeToolHost h;
    h.s.cfg.v["reduce_english_filter/idx"] = "2";
    h.s.cfg.v["reduce_english_filter/mode"] = "custom";
    h.s.cfg.lists["reduce_english_filter/words"] = {"foo"};
    auto f = suzu::addons::make_filter("reduce_english_filter");
    f->configure(h);
    CHECK(f->active(t::Input("foo").view()));
    CHECK(!f->active(t::Input("and").view()));

    h.s.cfg.v["reduce_english_filter/mode"] = "none";
    f->configure(h);
    CHECK(!f->active(t::Input("foo").view()));
}
