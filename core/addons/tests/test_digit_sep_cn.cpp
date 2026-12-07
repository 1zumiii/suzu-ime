#include "addons/addon_util.h"
#include "harness.h"

TCASE("digit_sep_cn 数字后标点接小写字母恢复中文标点") {
    t::FakeToolHost h;
    auto p = suzu::addons::make_processor("digit_sep_cn");
    CHECK(p != nullptr);
    p->configure(h);

    // 未处于 punct_number 状态时忽略
    CHECK(p->process({'a', 0}, t::Input(",").view(), h) == suzu::pipeline::KeyResult::Noop);

    // 处于 punct_number 状态且非 ascii_mode：恢复中文逗号并输入字母
    h.s.opts["punct_number"] = true;
    CHECK(p->process({'n', 0}, t::Input(",").view(), h) == suzu::pipeline::KeyResult::Accepted);
    CHECK_EQ(h.commits.size(), 1u);
    CHECK_EQ(h.commits[0], std::string("，"));
    CHECK_EQ(h.input_set, std::string("n"));

    // 大写字母或带 Ctrl 保持半角不拦截
    CHECK(p->process({'A', 0}, t::Input(".").view(), h) == suzu::pipeline::KeyResult::Noop);
    CHECK(p->process({'a', suzu::addons::kControlMask}, t::Input(":").view(), h) == suzu::pipeline::KeyResult::Noop);
}
