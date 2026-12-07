#include "addons/addon_util.h"
#include "harness.h"

TCASE("digit_sep_cn 数字后标点接小写字母恢复中文标点") {
    t::FakeToolHost h;
    auto p = suzu::addons::make_processor("digit_sep_cn");
    CHECK(p != nullptr);
    p->configure(h);

    // 第一段没有 punct_number 标签时忽略
    CHECK(p->process({'a', 0}, t::Input(",").view(), h) == suzu::pipeline::KeyResult::Noop);
    CHECK(h.sent.empty());

    // 暂存着半角分隔符：再按一次同一个键，再把字母送进按键流程
    h.tags.push_back("punct_number");
    CHECK(p->process({'n', 0}, t::Input(",").view(), h) == suzu::pipeline::KeyResult::Accepted);
    CHECK_EQ(h.sent.size(), 2u);
    CHECK_EQ(h.sent[0].first, ',');
    CHECK_EQ(h.sent[1].first, 'n');
    CHECK(h.commits.empty());

    // 大写字母、带 Ctrl、ascii_mode 时保持半角不拦截
    h.sent.clear();
    CHECK(p->process({'A', 0}, t::Input(".").view(), h) == suzu::pipeline::KeyResult::Noop);
    CHECK(p->process({'a', suzu::addons::kControlMask}, t::Input(":").view(), h) == suzu::pipeline::KeyResult::Noop);
    h.s.opts["ascii_mode"] = true;
    CHECK(p->process({'a', 0}, t::Input(":").view(), h) == suzu::pipeline::KeyResult::Noop);
    CHECK(h.sent.empty());
}
