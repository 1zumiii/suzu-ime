#include "harness.h"

TCASE("model_badge_filter 语法模型存在时为整句加标记") {
    t::FakeToolHost h;
    auto dir = t::fresh_dir("model_badge");
    h.s.ud = dir.string();

    auto f = suzu::addons::make_filter("model_badge_filter");
    CHECK(f != nullptr);

    // 模型文件不存在时不激活
    f->configure(h);
    CHECK(!f->active(t::Input("nihao").view()));

    // 创建模型文件后激活
    t::spit(dir / "wanxiang-lts-zh-hans.gram", "x");
    h.s.cfg.v["model_badge_filter/badge"] = "❖";
    f->configure(h);
    CHECK(f->active(t::Input("nihao").view()));

    auto c1 = t::item("今天天气不错", "sentence");
    c1.cand.comment = "注";
    auto c2 = t::item("今天", "phrase");
    auto out = t::run_filter(*f, t::Input("jintian"), {c1, c2}, 5);
    CHECK_EQ(out[0].cand.comment, std::string("注❖"));
    CHECK_EQ(out[1].cand.comment, std::string(""));
}
