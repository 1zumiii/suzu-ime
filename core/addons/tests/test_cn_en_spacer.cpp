#include "harness.h"

TCASE("cn_en_spacer 中英混排自动补空格") {
    t::FakeToolHost h;
    auto f = suzu::addons::make_filter("cn_en_spacer");
    CHECK(f != nullptr);
    f->configure(h);

    auto out = t::run_filter(*f, t::Input("vip"),
                             {t::item("VIP中P"), t::item("C++语言"), t::item("纯中文"),
                              t::item("pureEnglish"), t::item("已 有 空格A1中")},
                             10);
    CHECK_EQ(t::join(t::texts(out)), std::string("VIP 中 P,C++ 语言,纯中文,pureEnglish,已 有 空格 A1 中"));
    CHECK(out[0].cand.shadow);
    CHECK(!out[2].cand.shadow);
}
