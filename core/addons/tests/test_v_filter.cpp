#include "harness.h"

TCASE("v_filter v 模式单字符与特例符号优先") {
    t::FakeToolHost h;
    auto f = suzu::addons::make_filter("v_filter");
    CHECK(f != nullptr);
    f->configure(h);

    CHECK(!f->active(t::Input("v").view()));
    CHECK(!f->active(t::Input("van").view()));
    CHECK(!f->active(t::Input("ni").view()));
    CHECK(f->active(t::Input("va").view()));

    std::vector<t::Item> src = {
        t::item("van"),
        t::item("vain"),
        t::item("ā"),
        t::item("1️⃣"),
        t::item("Vs."),
        t::item("á"),
    };
    auto out = t::run_filter(*f, t::Input("va"), std::move(src), 10);
    CHECK_EQ(t::join(t::texts(out)), std::string("ā,1️⃣,Vs.,á,van,vain"));
}

TCASE("v_filter 惰性有界检查") {
    t::FakeToolHost h;
    auto f = suzu::addons::make_filter("v_filter");
    f->configure(h);

    std::vector<t::Item> src;
    for (int i = 0; i < 120; ++i) src.push_back(t::item("word" + std::to_string(i)));
    size_t pulled = 0;
    auto out = t::run_filter(*f, t::Input("va"), std::move(src), 6, &pulled);
    CHECK(out.size() >= 6);
    CHECK(pulled <= 6u + static_cast<size_t>(f->cap()));
}
