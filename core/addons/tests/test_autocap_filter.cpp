#include "harness.h"

TCASE("autocap_filter 首字母大写与全大写") {
    t::FakeToolHost h;
    auto f = suzu::addons::make_filter("autocap_filter");
    CHECK(f != nullptr);
    f->configure(h);

    // 小写或单字输入不激活
    CHECK(!f->active(t::Input("hello").view()));
    CHECK(!f->active(t::Input("H").view()));
    CHECK(f->active(t::Input("Hello").view()));
    CHECK(f->active(t::Input("HEllo").view()));

    // 首字母大写
    {
        auto out = t::run_filter(*f, t::Input("Hello"),
                                 {t::item("hello"), t::item("Hello"), t::item("你好"),
                                  t::item("hello world"), t::item("helloworld", "completion"),
                                  t::item("Photoshop", "phrase")},
                                 10);
        CHECK_EQ(t::join(t::texts(out)), std::string("Hello,Hello,你好,hello world,Helloworld,Photoshop"));
    }

    // 前两位大写 -> 全大写
    {
        auto out = t::run_filter(*f, t::Input("HEllo"),
                                 {t::item("hello"), t::item("helloworld", "completion")},
                                 10);
        CHECK_EQ(t::join(t::texts(out)), std::string("HELLO,HELLOWORLD"));
    }
}
