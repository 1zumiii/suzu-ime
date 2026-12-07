#include "addons/addon_util.h"
#include "harness.h"

TCASE("select_character 以词定字取首字与尾字及长句剩余保留") {
    t::FakeToolHost h;
    h.s.cfg.v["key_binder/select_first_character"] = "bracketleft";
    h.s.cfg.v["key_binder/select_last_character"] = "bracketright";

    auto p = suzu::addons::make_processor("select_character");
    CHECK(p != nullptr);
    p->configure(h);

    // 取首字
    {
        t::Item hl = t::item("计算机");
        h.hl = &hl;
        h.s.ctext = "计算机";
        h.commits.clear();
        h.cleared = false;
        h.input_set.clear();
        suzu::pipeline::KeyEvent ev{'[', 0};
        CHECK(p->process(ev, t::Input("jisuanji").view(), h) == suzu::pipeline::KeyResult::Accepted);
        CHECK_EQ(h.commits.size(), 1u);
        CHECK_EQ(h.commits[0], std::string("计"));
        CHECK(h.cleared);
        CHECK_EQ(h.input_set, std::string(""));
    }

    // 取尾字 + 长句保留未处理部分
    {
        t::Item hl = t::item("今天");
        h.hl = &hl;
        h.s.ctext = "我们今天tianqi";
        h.commits.clear();
        h.cleared = false;
        h.input_set.clear();
        suzu::pipeline::KeyEvent ev{']', 0};
        CHECK(p->process(ev, t::Input("womenjintiantianqi").view(), h) == suzu::pipeline::KeyResult::Accepted);
        CHECK_EQ(h.commits[0], std::string("我们天"));
        CHECK_EQ(h.input_set, std::string("tianqi"));
    }

    // Release 忽略
    {
        suzu::pipeline::KeyEvent rel{'[', suzu::addons::kReleaseMask};
        CHECK(p->process(rel, t::Input("abc").view(), h) == suzu::pipeline::KeyResult::Noop);
    }
}
