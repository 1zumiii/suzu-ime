// search@radical_pinyin、ab_question_translator 与快捷键解析单测
#include "addons/ab_question_translator.h"
#include "addons/addon_util.h"
#include "addons/search_filter.h"
#include "harness.h"

namespace {

using namespace t;

TCASE("addons.key_spec_ext") {
    auto f4 = suzu::addons::parse_key_spec("F4");
    CHECK(f4.valid && f4.keycode == 0xffc1 && f4.mask == 0);
    CHECK(f4.matches({0xffc1, 0}));

    auto cs_lower = suzu::addons::parse_key_spec("Control+Shift+d");
    auto cs_upper = suzu::addons::parse_key_spec("Control+Shift+D");
    CHECK(cs_lower.valid && cs_upper.valid);
    const int m = suzu::addons::kControlMask | suzu::addons::kShiftMask;
    CHECK(cs_lower.matches({'D', m}));
    CHECK(cs_lower.matches({'d', m}));
    CHECK(cs_upper.matches({'d', m}));
    CHECK(cs_upper.matches({'D', m}));

    // 带 Shift 的数字与符号：两种写法都认（Windows TIP 送 '#'，设置页可能录成 3 或 numbersign）
    auto digit = suzu::addons::parse_key_spec("Control+Shift+3");
    auto named = suzu::addons::parse_key_spec("Control+Shift+numbersign");
    CHECK(digit.matches({'#', m}) && digit.matches({'3', m}));
    CHECK(named.matches({'#', m}) && named.matches({'3', m}));
    CHECK(!digit.matches({'4', m}) && !digit.matches({'3', suzu::addons::kControlMask}));
    auto tilde = suzu::addons::parse_key_spec("Control+Shift+grave");
    CHECK(tilde.matches({'~', m}) && tilde.matches({'`', m}));
    // 不带 Shift 时仍按原键比较
    auto plain = suzu::addons::parse_key_spec("Control+grave");
    CHECK(plain.matches({'`', suzu::addons::kControlMask}) && !plain.matches({'~', suzu::addons::kControlMask}));
}

TCASE("addons.search_filter") {
    FakeToolHost h;
    h.tags = {"abc"};
    h.s.cfg.v["key_binder/search"] = "`";
    h.s.dict_texts["radical_pinyin:r"] = {"你", "他", "仁"};

    auto f = suzu::addons::make_filter("search@radical_pinyin");
    CHECK(f != nullptr);
    f->configure(h);

    // 普通拼音不激活
    Input plain("ni");
    CHECK(!f->active(plain.view()));

    // 带辅码激活并筛选（跳过 sentence）
    Input with_fuma("ni`r");
    CHECK(f->active(with_fuma.view()));
    std::vector<Item> src = {
        item("你", "phrase"),
        item("泥", "phrase"),
        item("你们", "phrase"),
        item("拟", "phrase"),
        item("你我", "sentence"),
    };
    auto out = run_filter(*f, with_fuma, std::move(src), 10);
    CHECK_EQ(join(texts(out)), std::string("你,你们"));

    // 开启单字优先：多字词排到后面
    h.s.opts["search_single_char"] = true;
    std::vector<Item> src2 = {
        item("你们", "phrase"),
        item("泥", "phrase"),
        item("你", "phrase"),
    };
    auto out2 = run_filter(*f, with_fuma, std::move(src2), 10);
    CHECK_EQ(join(texts(out2)), std::string("你,你们"));
}

TCASE("addons.ab_question") {
    FakeToolHost h;
    h.tags = {"abc"};
    h.s.sid = "rime_ice";
    h.s.cfg.v["translator/dictionary"] = "rime_ice";
    h.s.reverse["解"] = "jie xie";
    h.s.reverse["决"] = "jue";

    Cand jj;
    jj.text = "解决";
    jj.type = "phrase";
    jj.start = 0;
    jj.end = 6;
    jj.quality = 1.0;
    h.s.tails["jiejue"] = {jj};

    Cand normal;
    normal.text = "解没解决";
    normal.type = "sentence";
    normal.start = 0;
    normal.end = 12;
    normal.quality = 0.5;
    Cand other;
    other.text = "姐没解决";
    other.type = "sentence";
    other.start = 0;
    other.end = 12;
    other.quality = 0.8;
    h.s.tails["jiemeijiejue"] = {other};

    auto tr = suzu::addons::make_translator("ab_question_translator");
    CHECK(tr != nullptr);
    tr->configure(h);

    // 不含 mei/bu：O(1) 跳过
    Input plain("nihao");
    CHECK(!tr->accepts(plain.view()));

    Input q("jiemeijiejue");
    CHECK(tr->accepts(q.view()));
    std::vector<Item> out;
    tr->translate(q.view(), out);
    CHECK_EQ(out.size(), size_t{1});
    CHECK_EQ(out[0].cand.text, std::string("解没解决"));
    CHECK_EQ(out[0].cand.type, std::string("ab_question"));
    CHECK(out[0].origin == Origin::Tool);

    // 正常候选里已经有了：不再重复输出
    h.s.tails["jiemeijiejue"] = {normal};
    out.clear();
    tr->translate(q.view(), out);
    CHECK(out.empty());
}

}  // namespace
