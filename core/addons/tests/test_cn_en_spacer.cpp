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

TCASE("cn_en_spacer 去掉中英混排原词派生出的 emoji，保留混排的简繁派生") {
    t::FakeToolHost h;
    auto f = suzu::addons::make_filter("cn_en_spacer");
    f->configure(h);
    f->reset(t::Input("kaipaidui").view());
    t::Collect out;
    auto emoji = t::item("🥳", "simplified", "", suzu::pipeline::Origin::Derived);
    emoji.genuine = "开party";
    auto trad = t::item("開party", "simplified", "", suzu::pipeline::Origin::Derived);
    trad.genuine = "开party";
    auto plain = t::item("🎉", "simplified", "", suzu::pipeline::Origin::Derived);
    plain.genuine = "派对";
    f->push(t::item("开party"), out);
    f->push(std::move(emoji), out);
    f->push(std::move(trad), out);
    f->push(std::move(plain), out);
    f->flush(out);
    CHECK_EQ(out.out.size(), 3u);
    CHECK_EQ(out.out[0].cand.text, std::string("开 party"));
    CHECK_EQ(out.out[1].cand.text, std::string("開 party"));
    CHECK_EQ(out.out[2].cand.text, std::string("🎉"));
}
