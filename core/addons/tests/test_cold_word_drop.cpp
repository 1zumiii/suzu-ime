#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "addons/addon_util.h"
#include "addons/cold_word_drop.h"
#include "harness.h"
#include "logic/files.h"

namespace {

std::string mk_user_dir(const std::string & sub) {
    return t::fresh_dir("cwd_" + sub).string();
}

void write_raw(const std::string & p, const std::string & content) {
    std::filesystem::create_directories(std::filesystem::u8path(p).parent_path());
    std::ofstream ofs(std::filesystem::u8path(p), std::ios::binary | std::ios::trunc);
    ofs << content;
}

}  // namespace

TCASE("cold_word_drop 基本删词隐藏降频") {
    t::FakeToolHost h;
    h.s.ud = mk_user_dir("basic");
    write_raw(h.s.ud + "/suzu/cold_word_drop.tsv",
              "drop\t删我\n"
              "hide\t藏我\tnihao\n"
              "reduce\t降我\tnihao\n");

    auto f = suzu::addons::make_filter("cold_word_drop.filter");
    CHECK(f != nullptr);
    f->configure(h);

    t::Input in("ni hao");
    std::vector<t::Item> src = {
        t::item("降我", "phrase", "ni hao"),
        t::item("删我", "phrase", "ni hao"),
        t::item("藏我", "phrase", "ni hao"),
        t::item("甲", "phrase", "ni hao"),
        t::item("乙", "phrase", "ni hao"),
        t::item("丙", "phrase", "ni hao"),
        t::item("丁", "phrase", "ni hao"),
        t::item("藏我", "phrase", "other"),
    };
    auto out = t::run_filter(*f, in, std::move(src), 20);
    // 默认 idx=4：前 3 位甲、乙、丙，第 4 位起放降频词「降我」，再放「丁」与不同编码的「藏我」
    CHECK_EQ(t::join(t::texts(out)), std::string("甲,乙,丙,降我,丁,藏我"));
}

TCASE("cold_word_drop 派生候选随原词处理") {
    t::FakeToolHost h;
    h.s.ud = mk_user_dir("derived");
    write_raw(h.s.ud + "/suzu/cold_word_drop.tsv",
              "drop\t原词A\n"
              "reduce\t原词B\tcode\n");

    auto f = suzu::addons::make_filter("cold_word_drop.filter");
    f->configure(h);

    t::Item d_drop = t::item("🔥", "phrase", "code", t::Origin::Derived);
    d_drop.genuine = "原词A";
    t::Item d_red = t::item("😊", "phrase", "code", t::Origin::Derived);
    d_red.genuine = "原词B";

    t::Input in("code");
    std::vector<t::Item> src = {
        d_drop,
        d_red,
        t::item("一", "phrase", "code"),
        t::item("二", "phrase", "code"),
        t::item("三", "phrase", "code"),
        t::item("四", "phrase", "code"),
    };
    auto out = t::run_filter(*f, in, std::move(src), 20);
    CHECK_EQ(t::join(t::texts(out)), std::string("一,二,三,😊,四"));
}

TCASE("cold_word_drop 惰性有界与翻页续跑") {
    t::FakeToolHost h;
    h.s.ud = mk_user_dir("lazy");
    write_raw(h.s.ud + "/suzu/cold_word_drop.tsv", "reduce\t冷词\tpin\n");

    auto f = suzu::addons::make_filter("cold_word_drop.filter");
    f->configure(h);

    std::vector<t::Item> src;
    src.push_back(t::item("冷词", "phrase", "pin"));
    for (int i = 1; i <= 200; ++i) {
        src.push_back(t::item("词" + std::to_string(i), "phrase", "pin"));
    }

    size_t pulled = 0;
    auto page1 = t::run_filter(*f, t::Input("pin"), std::move(src), 6, &pulled);
    CHECK(page1.size() >= 6);
    CHECK(pulled <= 6u + static_cast<size_t>(f->cap()));
    CHECK_EQ(page1[0].cand.text, std::string("词1"));
    CHECK_EQ(page1[3].cand.text, std::string("冷词"));
}

TCASE("cold_word_drop 旧 Lua 文件自动迁移到 tsv") {
    t::FakeToolHost h;
    h.s.ud = mk_user_dir("migrate");
    write_raw(h.s.ud + "/lua/cold_word_drop/drop_words.lua",
              "local drop_words =\n{ \"示~例~\", \"旧删词\", }\nreturn drop_words\n");
    write_raw(h.s.ud + "/lua/cold_word_drop/hide_words.lua",
              "local hide_words =\n{\t[\"旧藏词\"] = { \"shil\", \"shili\", },\n}\nreturn hide_words\n");
    write_raw(h.s.ud + "/lua/cold_word_drop/reduce_freq_words.lua",
              "local reduce_freq_words =\n{\t[\"旧降词\"] = { \"yanshe\", },\n}\nreturn reduce_freq_words\n");

    auto f = suzu::addons::make_filter("cold_word_drop.filter");
    f->configure(h);

    // 迁移后生成 suzu/cold_word_drop.tsv，且旧文件仍在
    CHECK(suzu::logic::file_exists(h.s.ud + "/suzu/cold_word_drop.tsv"));
    CHECK(suzu::logic::file_exists(h.s.ud + "/lua/cold_word_drop/drop_words.lua"));

    std::vector<t::Item> src = {
        t::item("旧降词", "phrase", "yanshe"),
        t::item("旧删词", "phrase", "yanshe"),
        t::item("甲", "phrase", "yanshe"),
        t::item("乙", "phrase", "yanshe"),
        t::item("丙", "phrase", "yanshe"),
    };
    auto out = t::run_filter(*f, t::Input("yanshe"), std::move(src), 10);
    CHECK_EQ(t::join(t::texts(out)), std::string("甲,乙,丙,旧降词"));
}

TCASE("cold_word_drop 处理器按键写盘与刷新联动") {
    t::FakeToolHost h;
    h.s.ud = mk_user_dir("proc");

    auto p = suzu::addons::make_processor("cold_word_drop.processor");
    auto f = suzu::addons::make_filter("cold_word_drop.filter");
    CHECK(p != nullptr && f != nullptr);
    p->configure(h);
    f->configure(h);

    t::Item hl = t::item("难听词", "phrase", "nan ting");
    h.hl = &hl;
    t::Input in("nan ting");

    // Control+d 强制删词
    suzu::pipeline::KeyEvent ctrl_d{'d', suzu::addons::kControlMask};
    auto res = p->process(ctrl_d, in.view(), h);
    CHECK(res == suzu::pipeline::KeyResult::Accepted);
    CHECK_EQ(h.refreshed, 1);
    CHECK(suzu::logic::file_exists(h.s.ud + "/suzu/cold_word_drop.tsv"));

    // 同一进程 filter 立刻生效，无需重启
    std::vector<t::Item> src = {
        t::item("难听词", "phrase", "nan ting"),
        t::item("好听词", "phrase", "nan ting"),
    };
    auto out = t::run_filter(*f, in, std::move(src), 10);
    CHECK_EQ(t::join(t::texts(out)), std::string("好听词"));

    // Release 事件应忽略
    suzu::pipeline::KeyEvent rel_d{'d', suzu::addons::kControlMask | suzu::addons::kReleaseMask};
    CHECK(p->process(rel_d, in.view(), h) == suzu::pipeline::KeyResult::Noop);
}

TCASE("cold_word_drop 置顶快捷键") {
    t::FakeToolHost h;
    h.s.ud = mk_user_dir("pin");
    auto p = suzu::addons::make_processor("cold_word_drop.processor");
    auto f = suzu::addons::make_filter("cold_word_drop.filter");
    p->configure(h);
    f->configure(h);
    t::Input in("xiao yi");
    auto src = [] {
        t::Item d = t::item("😀", "phrase", "xiao yi", t::Origin::Derived);
        d.genuine = "小翼";
        return std::vector<t::Item>{t::item("校医", "phrase", "xiao yi"), t::item("小姨", "phrase", "xiao yi"),
                                    t::item("效益", "phrase", "xiao yi"), d, t::item("小翼", "phrase", "xiao yi"),
                                    t::item("小义", "phrase", "xiao yi")};
    };
    const suzu::pipeline::KeyEvent ctrl_t{'t', suzu::addons::kControlMask};

    // 置顶“小翼”：提到最前并打标记，派生候选不跟着提
    t::Item hl = t::item("小翼", "phrase", "xiao yi");
    h.hl = &hl;
    CHECK(p->process(ctrl_t, in.view(), h) == suzu::pipeline::KeyResult::Accepted);
    CHECK_EQ(h.refreshed, 1);
    auto out = t::run_filter(*f, in, src(), 10);
    CHECK_EQ(t::join(t::texts(out)), std::string("小翼,校医,小姨,效益,😀,小义"));
    CHECK(!out.empty() && out[0].cand.pinned);
    CHECK(out.size() == 6 && !out[1].cand.pinned && !out[4].cand.pinned);

    // 再置顶“效益”（之前被降频）：最新的排最前，降频记录清掉
    write_raw(h.s.ud + "/suzu/cold_word_drop.tsv",
              "reduce\t效益\txiaoyi\npin\t小翼\txiaoyi\n");
    p->configure(h);
    f->configure(h);
    t::Item hl2 = t::item("效益", "phrase", "xiao yi");
    h.hl = &hl2;
    CHECK(p->process(ctrl_t, in.view(), h) == suzu::pipeline::KeyResult::Accepted);
    out = t::run_filter(*f, in, src(), 10);
    CHECK_EQ(t::join(t::texts(out)), std::string("效益,小翼,校医,小姨,😀,小义"));
    CHECK(out.size() == 6 && out[0].cand.pinned && out[1].cand.pinned && !out[2].cand.pinned);
    std::string tsv;
    {
        std::ifstream ifs(std::filesystem::u8path(h.s.ud + "/suzu/cold_word_drop.tsv"), std::ios::binary);
        tsv.assign(std::istreambuf_iterator<char>(ifs), {});
    }
    CHECK_EQ(tsv, std::string("pin\t效益\txiaoyi\npin\t小翼\txiaoyi\n"));

    // 别的输入码不受影响
    t::Input in2("xiao");
    out = t::run_filter(*f, in2, {t::item("小", "phrase", "xiao"), t::item("小翼", "phrase", "xiao yi")}, 10);
    CHECK_EQ(t::join(t::texts(out)), std::string("小,小翼"));

    // 对已置顶的再按一次：取消
    CHECK(p->process(ctrl_t, in.view(), h) == suzu::pipeline::KeyResult::Accepted);
    h.hl = &hl;
    CHECK(p->process(ctrl_t, in.view(), h) == suzu::pipeline::KeyResult::Accepted);
    out = t::run_filter(*f, in, src(), 10);
    CHECK_EQ(t::join(t::texts(out)), std::string("校医,小姨,效益,😀,小翼,小义"));
    CHECK(out.size() == 6 && !out[0].cand.pinned);

    // 置顶词在缓冲上限之后才出现：不丢候选，按原顺序输出
    write_raw(h.s.ud + "/suzu/cold_word_drop.tsv", "pin\t远词\txiaoyi\n");
    f->configure(h);
    std::vector<t::Item> many;
    for (int i = 0; i < 40; i++) many.push_back(t::item("词" + std::to_string(i), "phrase", "xiao yi"));
    many.push_back(t::item("远词", "phrase", "xiao yi"));
    out = t::run_filter(*f, in, std::move(many), 100);
    CHECK_EQ(out.size(), 41u);
    CHECK(out.size() == 41 && out[0].cand.text == "词0" && out[40].cand.text == "远词");
}

TCASE("cold_word_drop 按动作名置顶、隐藏、降频（手机长按菜单）") {
    t::FakeToolHost h;
    h.s.ud = mk_user_dir("action");
    auto p = suzu::addons::make_processor("cold_word_drop.processor");
    auto f = suzu::addons::make_filter("cold_word_drop.filter");
    p->configure(h);
    t::Input in("xiao yi");
    auto src = [] {
        return std::vector<t::Item>{t::item("校医", "phrase", "xiao yi"), t::item("小姨", "phrase", "xiao yi"),
                                    t::item("效益", "phrase", "xiao yi"), t::item("小翼", "phrase", "xiao yi"),
                                    t::item("小义", "phrase", "xiao yi"), t::item("笑意", "phrase", "xiao yi")};
    };
    // 不认识的动作、没有高亮候选：不处理
    CHECK(p->action("pin", in.view(), h) == suzu::pipeline::KeyResult::Noop);
    t::Item pin = t::item("小翼", "phrase", "xiao yi");
    h.hl = &pin;
    CHECK(p->action("frobnicate", in.view(), h) == suzu::pipeline::KeyResult::Noop);

    CHECK(p->action("pin", in.view(), h) == suzu::pipeline::KeyResult::Accepted);
    t::Item hide = t::item("校医", "phrase", "xiao yi");
    h.hl = &hide;
    CHECK(p->action("hide", in.view(), h) == suzu::pipeline::KeyResult::Accepted);
    t::Item red = t::item("小姨", "phrase", "xiao yi");
    h.hl = &red;
    CHECK(p->action("reduce", in.view(), h) == suzu::pipeline::KeyResult::Accepted);
    CHECK_EQ(h.refreshed, 3);
    f->configure(h);
    auto out = t::run_filter(*f, in, src(), 10);
    // 小翼置顶；校医隐藏；小姨降到置顶词之后的第 4 位
    CHECK_EQ(t::join(t::texts(out)), std::string("小翼,效益,小义,笑意,小姨"));
    CHECK(!out.empty() && out[0].cand.pinned);

    // 再对置顶词执行 pin：取消
    h.hl = &pin;
    CHECK(p->action("pin", in.view(), h) == suzu::pipeline::KeyResult::Accepted);
    f->configure(h);
    out = t::run_filter(*f, in, src(), 10);
    CHECK(!out.empty() && !out[0].cand.pinned);
}

namespace {

suzu::pipeline::Entry gen_entry(const std::string & text, const std::string & preedit) {
    suzu::pipeline::Entry e;
    e.cand.text = text;
    e.cand.type = "phrase";
    e.cand.preedit = preedit;
    e.cand.src = -1;
    e.menu_index = -1;
    e.origin = suzu::pipeline::Origin::Suzu;
    return e;
}

std::string entry_texts(const std::vector<suzu::pipeline::Entry> & v) {
    std::string s;
    for (const auto & e : v) s += (s.empty() ? "" : ",") + e.cand.text;
    return s;
}

}  // namespace

TCASE("cold_word_drop 删词与隐藏也作用于 AI 重排新加的候选") {
    const std::string ud = mk_user_dir("generated");
    write_raw(ud + "/suzu/cold_word_drop.tsv",
              "drop\t校医\n"
              "hide\t小姨\txiaoyi\n"
              "reduce\t效益\txiaoyi\n");
    auto check = suzu::addons::make_cold_word_check(ud);
    CHECK(check("校医", "xiaoyi"));
    CHECK(check("校医", "xiao"));            // 删词不分输入码
    CHECK(check("小姨", "xiao yi"));         // 输入码里的空格去掉再比
    CHECK(!check("小姨", "xiao"));           // 隐藏只在记下的输入码下生效
    CHECK(!check("效益", "xiaoyi"));         // 降频不在这里处理

    suzu::pipeline::Entry rime;
    rime.cand.text = "校医";
    rime.cand.src = 0;
    rime.menu_index = 0;
    std::vector<suzu::pipeline::Entry> list = {
        gen_entry("校医", "xiao yi"),   // 模型生成的已删词：去掉
        rime,                           // Rime 菜单里的候选已由冷词过滤器处理过：这里不动
        gen_entry("小姨", ""),          // 没有 preedit：用整段输入码判隐藏
        gen_entry("小姨", "xiao"),      // 别的输入码：留下
        gen_entry("效益", "xiao yi"),
        gen_entry("笑意", "xiao yi"),
    };
    suzu::addons::drop_cold_generated(list, check, "xiaoyi");
    CHECK_EQ(entry_texts(list), std::string("校医,小姨,效益,笑意"));
    CHECK(list.size() == 4 && list[0].menu_index == 0 && list[1].cand.preedit == "xiao");

    // 没有查询函数（方案里没有冷词过滤器）：原样保留
    std::vector<suzu::pipeline::Entry> keep = {gen_entry("校医", "")};
    suzu::addons::drop_cold_generated(keep, suzu::addons::ColdWordCheck{}, "xiaoyi");
    CHECK_EQ(keep.size(), 1u);
}

TCASE("cold_word_drop 对 AI 新加的候选按快捷键删除后立即生效") {
    t::FakeToolHost h;
    h.s.ud = mk_user_dir("generated_key");
    auto check = suzu::addons::make_cold_word_check(h.s.ud);
    auto p = suzu::addons::make_processor("cold_word_drop.processor");
    p->configure(h);
    t::Input in("xiao yi");
    // 高亮的是模型生成的候选（会话里来源为 Suzu、菜单下标 -1）
    t::Item gen = t::item("笑意", "phrase", "xiao yi");
    gen.origin = suzu::pipeline::Origin::Suzu;
    h.hl = &gen;
    CHECK(!check("笑意", "xiaoyi"));
    CHECK(p->action("drop", in.view(), h) == suzu::pipeline::KeyResult::Accepted);
    CHECK(check("笑意", "xiaoyi"));
    std::vector<suzu::pipeline::Entry> list = {gen_entry("笑意", "xiao yi"), gen_entry("效益", "xiao yi")};
    suzu::addons::drop_cold_generated(list, check, "xiaoyi");
    CHECK_EQ(entry_texts(list), std::string("效益"));

    // 另一个会话重新加载存储后仍然有效（存进了 cold_word_drop.tsv）
    auto f = suzu::addons::make_filter("cold_word_drop.filter");
    f->configure(h);
    CHECK(check("笑意", "xiaoyi"));
}
