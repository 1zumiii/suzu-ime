// 完整会话：AI 重排、生成候选、最近使用、回执、快捷键与工具处理器。用假的推理后端，只写参数给出的临时目录。
#include "logic/switch_key.h"
#include "session/lunar.h"

#include <iterator>
#include <random>

#include "session_fixture.h"

namespace {

void test_config() {
    const auto c = session::FlatConfig::parse("a/b=1\na/c=x=y\r\na/l/@0=p\na/l/@1=q\nbad\n=no\na/t=true\na/d=1.5\n");
    CHECK(c.get_int("a/b") == 1 && c.get_string("a/c") == "x=y" && c.get_bool("a/t") == true && c.get_double("a/d") == 1.5);
    CHECK(!c.get_int("a/c") && !c.get_bool("a/b") && !c.get_string("a"));
    CHECK(c.get_list("a/l") == (std::vector<std::string>{"p", "q"}) && c.get_list("a").empty() && c.get_keys("a/l").empty());
    CHECK(session::FlatConfig::parse("k/z=1\nk/b/x=1\nk/b-c=1\nk/b=2\nk/b=3\n").get_keys("k") == (std::vector<std::string>{"z", "b", "b-c"}));
    CHECK(session::FlatConfig::parse("k/b=2\nk/b=3\n").get_int("k/b") == 2);
    const auto eq = session::FlatConfig::parse("p/+=＋\np/===\nq/==＝\nr/=/@0=a\nr/=/@1=b\n");      // 标点表里键名就是“=”
    CHECK(eq.get_string("p/=") == "=" && eq.get_string("q/=") == "＝" && eq.get_list("r/=") == (std::vector<std::string>{"a", "b"}));
    CHECK(c.get_keys("a") == (std::vector<std::string>{"b", "c", "l", "t", "d"}));
}

void test_rerank() {
    Fixture f("rerank");
    f.ai.context = "上班打卡统计";
    auto s = f.make();
    CHECK(top(type(s, "gongshi")) == "公式");                  // 关 AI：词频
    s.key(input::kEscape, 0);
    s.set_option("ai_rerank", true);
    f.ai.favour = {{"工时", -3}, {"公式", -9}};
    input::Output o = type(s, "gongshi");
    CHECK(top(o) == "工时" && has(o, "公式") && has(o, "攻势"));
    // 打得太快时这一键先不问模型，之后补排
    s.key(input::kBackspace, 0);
    o = s.key('i', 0, true);
    CHECK(top(o) == "公式" && s.option("ai_rerank"));
    o = s.refresh(o.view.query_id);
    CHECK(top(o) == "工时");
    o = s.key(input::kSpace, 0);
    CHECK(o.commit == "工时");
    s.receipt(o.commit_id, true);
    CHECK(f.core->words().count("工时") == 1);
    s.set_option("ai_rerank", false);
    CHECK(top(type(s, "gongshi")) == "公式" || top(s.view()) == "工时");
}

void test_generated() {   // 模型生成、词库里没有的词：对得上读音就是正式候选，能选、能学，下次直接出现
    Fixture f("gen");
    f.ai.context = "打个招呼";
    f.ai.generated = {"毫事", "你是"};
    f.ai.favour = {{"毫事", -1}, {"好是", -15}, {"你是", -2}};
    auto s = f.make();
    s.set_option("ai_rerank", true);
    input::Output o = type(s, "haoshi");
    CHECK(top(o) == "毫事");
    o = s.key(input::kSpace, 0);
    CHECK(o.commit == "毫事");
    s.receipt(o.commit_id, true);
    CHECK(f.core->words().count("毫事") == 1);
    f.ai.generated.clear();
    CHECK(has(type(s, "haoshi"), "毫事"));
}

void test_generated_base() {   // 生成的候选也有基础分：模型打平时常用的在前
    Fixture f("genbase");
    f.ai.context = "随便写点什么";
    f.ai.generated = {"毫事", "毫是"};
    f.ai.favour = {{"毫事", -1}, {"毫是", -1}};
    auto s = f.make();
    s.set_option("ai_rerank", true);
    CHECK(top(type(s, "haoshi")) == "毫是");
}

void test_pool() {   // 重排拿到的整句比显示的多，同样的文字只出现一次
    Fixture f("pool");
    f.ai.context = "随便写点什么";
    auto s = f.make();
    s.set_option("ai_rerank", true);
    f.ai.favour = {{"你好攻势", -1}};
    const input::Output o = type(s, "nihaogongshi");
    CHECK(top(o) == "你好攻势");
    int full = 0;
    for (const auto & c : o.view.candidates) {
        full += c.size() == 12;
        CHECK(std::count(o.view.candidates.begin(), o.view.candidates.end(), c) == 1);
    }
    CHECK(full == 2);
}

void test_receipt_and_undo() {
    Fixture f("receipt");
    const fs::path log = fs::u8path(f.env.user_dir) / "recent_words.tsv";
    auto lines = [&] { std::ifstream in(log); return std::count(std::istreambuf_iterator<char>(in), {}, '\n'); };
    auto s = f.make();
    input::Output o = (type(s, "nihao"), s.key(input::kSpace, 0));
    CHECK(o.commit == "你好" && lines() == 0);
    s.receipt(o.commit_id, false);                             // 宿主拒绝：什么都不记
    CHECK(lines() == 0 && f.core->words().count("你好") == 0);
    o = (type(s, "nihao"), s.key(',', 0));                     // 用标点上屏也算用过
    CHECK(o.commit == "你好，");
    s.receipt(o.commit_id, true);
    s.receipt(o.commit_id, true);
    CHECK(lines() == 1);
    o = (type(s, "nihao"), s.key(input::kSpace, 0));
    s.receipt(o.commit_id, true);
    CHECK(lines() == 2 && f.core->words().count("你好") == 2);
    CHECK(!s.key(input::kBackspace, 0).handled);               // 立刻退格：两处都撤回
    CHECK(lines() == 1 && f.core->words().count("你好") == 1);
}

int file_lines(const fs::path & p) {
    std::ifstream in(p);
    return static_cast<int>(std::count(std::istreambuf_iterator<char>(in), {}, '\n'));
}

void test_restricted() {   // 密码框、无痕窗口：什么都不学，以上屏那一刻为准
    Fixture f("restricted");
    const fs::path dir = fs::u8path(f.env.user_dir);
    logic::shared().pairs.reset_all();                         // 词对存储由全进程共用，这里换到本用例的目录
    f.core->habits().open((dir / "habits.tsv").u8string());
    CHECK(f.core->words().open((dir / "user.tsv").u8string(), nullptr));
    auto s = f.make();
    const auto commit = [&](const char * keys) { type(s, keys); return s.key(input::kSpace, 0).commit_id; };
    s.set_option("ai_no_log", true);
    s.receipt(commit("nihao"), true);
    const uint64_t late = commit("gongshi");
    s.set_option("ai_no_log", false);
    s.receipt(late, true);                                     // 回执到时已经换到普通输入框
    CHECK(f.core->words().size() == 0 && file_lines(dir / "recent_words.tsv") == 0 && file_lines(dir / "recent_pairs.tsv") == 0);
    CHECK(file_lines(dir / "user.tsv") <= 1 && file_lines(dir / "habits.tsv") <= 1);
    // 反过来：普通输入框里上屏的词，进了受限输入框回执才到，照学
    const uint64_t normal = commit("nihao");
    s.set_option("ai_no_log", true);
    s.receipt(normal, true);
    CHECK(f.core->words().count("你好") == 1 && file_lines(dir / "recent_words.tsv") == 1);
    CHECK(!s.key(input::kBackspace, 0).handled);               // 受限框里的退格不撤回那边的词
    CHECK(f.core->words().count("你好") == 1 && file_lines(dir / "recent_words.tsv") == 1);
    s.set_option("ai_no_log", false);
    s.receipt(commit("gongshi"), true);                        // 前词没有跨过受限输入框连起来
    CHECK(f.core->words().count("公式") == 1 && file_lines(dir / "recent_pairs.tsv") == 0);
}

void test_undo_before_receipt() {   // 回执还没到就退格：各处都不学
    Fixture f("early_undo");
    logic::shared().pairs.reset_all();
    const fs::path dir = fs::u8path(f.env.user_dir);
    auto s = f.make();
    const auto commit = [&](const char * keys) { type(s, keys); return s.key(input::kSpace, 0).commit_id; };
    s.receipt(commit("nihao"), true);
    CHECK(file_lines(dir / "recent_words.tsv") == 1);
    const uint64_t id = commit("gongshi");
    CHECK(!s.key(input::kBackspace, 0).handled);
    s.receipt(id, true);
    CHECK(f.core->words().count("公式") == 0);
    CHECK(file_lines(dir / "recent_words.tsv") == 1 && file_lines(dir / "recent_pairs.tsv") == 0 && file_lines(dir / "recent_choices.tsv") == 0);
    // 撤的是没有回执的这一次，同一个词先前学过的不受影响
    s.receipt(commit("nihao"), true);
    const int words = file_lines(dir / "recent_words.tsv");
    const uint64_t again = commit("nihao");
    s.key(input::kBackspace, 0);
    s.receipt(again, true);
    CHECK(f.core->words().count("你好") == 2 && file_lines(dir / "recent_words.tsv") == words);
    // 宿主拒绝：选词那一刻记下的选择也撤回
    s.receipt(commit("nihao"), true);
    const int choices = file_lines(dir / "recent_choices.tsv");
    const uint64_t no = commit("gongshi");
    CHECK(file_lines(dir / "recent_choices.tsv") == choices + 1);
    s.receipt(no, false);
    CHECK(file_lines(dir / "recent_choices.tsv") == choices && file_lines(dir / "recent_pairs.tsv") == 0);
}

void test_stale_candidates() {   // 选标点、暂存分隔符时，词库快捷键不能作用到上一次的候选
    Fixture f("stale");
    auto s = f.make();
    const auto ctrl = [&](char c) { return s.key(c, input::kControl); };
    const char * const modes[] = {"3,", "<"};
    for (const char * mode : modes) {
        type(s, "nihao");
        s.key(input::kSpace, 0);
        CHECK(type(s, mode).view.policy.composing);
        for (char c : {'d', 'x', 'j', 't'}) ctrl(c);
        s.key('[', 0);                                         // 以词定字也不行
        s.key(input::kEscape, 0);
        CHECK(top(type(s, "nihao")) == "你好");
        s.key(input::kEscape, 0);
    }
    std::ifstream in(fs::u8path(f.env.user_dir) / "suzu" / "cold_word_drop.tsv");
    const std::string saved((std::istreambuf_iterator<char>(in)), {});
    CHECK(saved.find("你好") == std::string::npos);
    CHECK(type(s, "<").view.candidates.size() == 2 && s.key('[', 0).commit == "《【");
}

void test_policy() {   // 宿主按快照预判的结果与实际一致，快捷键也算在内
    Fixture f("policy");
    auto s = f.make();
    const auto agree = [&](int key, int mods) {
        const bool want = input::decide_key(s.view().view.policy, key, mods);
        const bool got = s.key(key, mods).handled;
        CHECK(want == got);
        return got;
    };
    CHECK(!agree('t', input::kControl));
    CHECK(agree('#', input::kControl | input::kShift) && agree('3', input::kControl | input::kShift));
    type(s, "gongshi");
    CHECK(agree('t', input::kControl) && !agree('k', input::kControl) && agree(input::kDelete, input::kControl));
    s.key(input::kEscape, 0);
    const uint64_t before = s.view().view.policy.version;
    std::ofstream(f.env.user_dir + "/suzu_settings.yaml") << "patch:\n  \"key_binder/drop_cand\": \"Control+k\"\n  \"key_binder/toggle_ascii_punct\": \"F6\"\n  \"key_binder/delete_candidate\": \"Control+Shift+u\"\n";
    logic::RuntimeOverrides::notify_changed();
    type(s, "gongshi");
    CHECK(s.view().view.policy.version != before);
    CHECK(agree('U', input::kControl | input::kShift) && agree(0xffc3, 0) && agree(0xffc3, 0) && !agree('d', input::kControl));
    CHECK(!agree('3', input::kControl | input::kShift) && agree('k', input::kControl));
    std::mt19937 rnd(136);
    const int keys[] = {'n','i','h','a','o','g','s','3',',','<','[',']','#','d','x','j','t','k','u','U',' ',input::kBackspace,input::kReturn,input::kEscape,
                        input::kDelete,input::kDown,input::kLeft,input::kTab,input::kShiftL,0xffc3,0xffc1};
    const int mods[] = {0,0,0,0,0,0,input::kControl,input::kShift,input::kControl|input::kShift,input::kAlt,input::kSuper};
    for (int i = 0; i < 20000 && !g_failed; i++) {
        const auto o = s.view();
        agree(keys[rnd() % std::size(keys)], mods[rnd() % std::size(mods)]);
        if (rnd() % 50 == 0) s.set_option("ascii_mode", rnd() % 3 == 0);
        if (rnd() % 20 == 0 && !o.view.candidates.empty()) s.select(o.view.page_token, static_cast<int>(rnd() % o.view.candidates.size()));
    }
}

void test_switch_key_setting() {   // 设置里的中英切换键与全半角快捷键，改了立即生效
    Fixture f("switch-key");
    auto s = f.make();
    const auto set = [&](const std::string & lines) {
        std::ofstream(f.env.user_dir + "/suzu_settings.yaml") << "patch:\n  \"llm_rerank/max_candidates\": 10\n" << lines;
        logic::RuntimeOverrides::notify_changed();
    };
    const auto ascii = [&] { return s.option("ascii_mode"); };
    const auto press = [&](int key, int mods) {            // 宿主的预判要与实际一致
        const bool want = input::decide_key(s.view().view.policy, key, mods);
        const input::Output o = s.key(key, mods);
        CHECK(want == o.handled);
        return o;
    };
    const auto tap = [&](int key) { s.key(key, 0); return s.key(key, input::kRelease); };
    const int f6 = 0xffc3;
    tap(input::kControlL);
    CHECK(!ascii() && !s.option(logic::kCtrlSwitchOption));
    CHECK(tap(input::kShiftL).view.policy.ascii && !tap(input::kShiftL).view.policy.ascii);
    CHECK(!press(' ', input::kControl).handled && !s.option("full_shape"));       // 全半角默认没有键

    set("  \"key_binder/toggle_ascii_mode\": \"Control\"\n  \"key_binder/toggle_full_shape\": \"F6\"\n");
    CHECK(s.option(logic::kCtrlSwitchOption));             // 不用先按键
    tap(input::kShiftL);
    CHECK(!ascii());
    CHECK(tap(input::kControlL).view.policy.ascii && !tap(input::kControlR).view.policy.ascii);
    CHECK(press(f6, 0).handled && s.option("full_shape") && press(f6, 0).handled && !s.option("full_shape"));

    set("  \"key_binder/toggle_ascii_mode\": \"Control+Shift+m\"\n");
    CHECK(!s.option(logic::kCtrlSwitchOption));
    CHECK(press('M', input::kControl | input::kShift).handled && ascii());        // 英文时也能切回
    CHECK(press('m', input::kControl | input::kShift).handled && !ascii());
    type(s, "nihao");
    const input::Output o = press('M', input::kControl | input::kShift);
    CHECK(o.handled && o.commit == "nihao" && ascii());
    press('M', input::kControl | input::kShift);
    tap(input::kShiftL), tap(input::kControlL);
    CHECK(!ascii() && !press(f6, 0).handled);

    set("  \"key_binder/toggle_ascii_mode\": \"Alt\"\n");
    tap(input::kAltL);
    CHECK(ascii() == logic::kLoneAlt);                     // Windows 不支持单独的 Alt，仍按 Shift
    if (ascii()) tap(input::kAltL);
    for (const char * bad : {"", "m", "Super", "nonsense", "Shift"}) {           // 留空、写错的按默认
        set(std::string("  \"key_binder/toggle_ascii_mode\": \"") + bad + "\"\n");
        CHECK(!press('m', input::kControl).handled);
        CHECK(tap(input::kShiftL).view.policy.ascii && !tap(input::kShiftL).view.policy.ascii);
    }
}

void test_key_options() {      // 切换键、翻页键、选词键从配置里读
    using S = input::SwitchStyle;
    using B = input::KeyBinding;
    const auto read = [](const std::string & text, const std::string & base = "") {
        const auto b = session::FlatConfig::parse(base);
        return session::read_options(session::FlatConfig::parse(text), nullptr, &b);
    };
    input::Options o = read("a=1\n");
    CHECK(o.shift_left == S::CommitCode && o.shift_right == S::None && o.caps == S::Clear && o.bindings.size() == 2 && !o.ignored_keys);
    const std::string base = "ascii_composer/switch_key/Shift_L=inline_ascii\nascii_composer/switch_key/Shift_R=commit_text\n"
                             "ascii_composer/switch_key/Caps_Lock=commit_code\nascii_composer/switch_key/Control_L=noop\n";
    o = read("a=1\n", base);
    CHECK(o.shift_left == S::Inline && o.shift_right == S::CommitText && o.caps == S::CommitCode && !o.ignored_keys);
    o = read("ascii_composer/switch_key/Shift_L=noop\nascii_composer/switch_key/Control_L=clear\n", base);   // 方案自己写了就只看方案的
    CHECK(o.shift_left == S::None && o.shift_right == S::None && o.ignored_keys == 1);
    const auto bind = [](int i, const std::string & when, const std::string & accept, const std::string & to) {
        const std::string at = "key_binder/bindings/@" + std::to_string(i);
        return at + "/when=" + when + "\n" + at + "/accept=" + accept + "\n" + at + "/" + to + "\n";
    };
    o = read(bind(0, "has_menu", "comma", "send=Page_Down") + bind(1, "paging", "comma", "send=Page_Up") + bind(2, "always", "Control+Shift+3", "toggle=ascii_punct") +
             bind(3, "has_menu", "semicolon", "send=2") + bind(4, "always", "Control+m", "toggle=ascii_mode") + bind(5, "has_menu", "comma", "send=3") +
             bind(6, "composing", "Control+p", "send=Up") + "menu/alternative_select_keys=ASDF\nmenu/alternative_select_labels/@0=①\n");
    CHECK(o.bindings.size() == 5 && o.ignored_keys == 1 && o.select_keys == "ASDF" && o.select_labels == std::vector<std::string>{"①"});
    if (o.bindings.size() != 5) return;
    CHECK(o.bindings[0].when == B::Paging && o.bindings[0].to == input::kPageUp && o.bindings[1].to == '3' && o.bindings[2].to == '2');
    CHECK(o.bindings[3].to == input::kPageDown && o.bindings[4].key == 'p' && o.bindings[4].mods == input::kControl && o.bindings[4].when == B::Composing);
}

int at(const input::Output & o, const std::string & t) {
    const auto & c = o.view.candidates;
    const auto i = std::find(c.begin(), c.end(), t);
    return i == c.end() ? -1 : static_cast<int>(i - c.begin());
}

void test_keys() {
    Fixture f("keys");
    auto s = f.make();
    CHECK(type(s, "nihao").view.cuts == (std::vector<uint32_t>{2, 5}));
    input::Output o = s.key(']', 0);                           // 以词定字
    CHECK(o.commit == "好" && !o.view.policy.composing);
    CHECK((type(s, "nihao"), s.key('[', 0)).commit == "你");
    CHECK(!s.option("ascii_punct") && s.key('3', input::kControl | input::kShift).handled && s.option("ascii_punct"));
    CHECK(!s.key(',', 0).handled);
    s.set_option("ascii_punct", false);
    CHECK(s.key(',', 0).commit == "，" && s.key('"', 0).commit == "“" && s.key('"', 0).commit == "”");
    s.key('3', 0);
    CHECK(s.key(',', 0).view.policy.composing && s.key('5', 0).commit == ",5");
    CHECK(type(s, "rq").view.candidates.size() >= 2);          // 日期工具
    CHECK(s.key(input::kSpace, 0).commit.size() >= 8);
    CHECK(type(s, "ni@hao").view.candidates.empty() && s.key(input::kReturn, 0).commit == "ni@hao");
    s.set_option("ascii_mode", true);
    CHECK(!s.key('n', 0).handled && s.option("ascii_mode"));
}

void test_word_keys() {   // 删词、隐藏、降频、置顶，以及在设置里改键
    Fixture f("word_keys");
    using V = std::vector<std::string>;
    auto s = f.make();
    const auto ctrl = [&](char c) { return s.key(c, input::kControl); };
    const auto again = [&](const char * keys) { s.key(input::kEscape, 0); return type(s, keys); };
    const auto first4 = [](const input::Output & o) { return V(o.view.candidates.begin(), o.view.candidates.begin() + std::min<size_t>(4, o.view.candidates.size())); };
    CHECK(!ctrl('d').handled && !ctrl('t').handled);           // 没在输入时归应用
    CHECK(first4(type(s, "gongshi")) == (V{"公式", "公事", "攻势", "工时"}));
    s.key(input::kDown, 0);
    CHECK(ctrl('t').handled && first4(s.view()) == (V{"公事", "公式", "攻势", "工时"}));
    CHECK(top(again("gongshi")) == "公事" && ctrl('t').handled && top(s.view()) == "公式");       // 再按一次取消
    CHECK(ctrl('x').handled && !has(again("gongshi"), "公式"));
    CHECK(ctrl('d').handled && !has(again("gongshi"), "公事"));
    CHECK(top(again("shi")) == "是" && ctrl('j').handled && top(s.view()) != "是" && has(s.view(), "是"));   // 降频：分数最高也不排回去
    CHECK(top(again("shi")) != "是");
    // 选过前一段后置顶：记在这一段的编码下，单独打这一段也置顶
    s.key(input::kEscape, 0);
    input::Output o = type(s, "nihaogongshi");
    const int hello = at(o, "你好");
    CHECK(hello >= 0);
    o = s.select(o.view.page_token, hello);
    const int work = at(o, "工时");
    CHECK(o.view.picked == "你好" && work > 0);
    s.highlight(o.view.page_token, work);
    CHECK(ctrl('t').handled && top(s.view()) == "工时" && s.view().view.picked == "你好");
    CHECK(top(again("gongshi")) == "工时");
    s.key(input::kEscape, 0);
    // 设置里改的键立即生效，原来的键不再管用
    std::ofstream(f.env.user_dir + "/suzu_settings.yaml") << "patch:\n  \"key_binder/drop_cand\": \"Control+k\"\n  \"key_binder/select_first_character\": \"comma\"\n";
    logic::RuntimeOverrides::notify_changed();
    type(s, "nihao");
    CHECK(!ctrl('d').handled && has(s.view(), "你好"));
    CHECK(s.key(',', 0).commit == "你");
    type(s, "nihao");
    CHECK(ctrl('k').handled && !has(again("nihao"), "你好"));
}

void test_partial() {   // 分段选词时后处理照常工作
    Fixture f("partial");
    f.ai.context = "随便写点什么";
    auto s = f.make();
    s.set_option("ai_rerank", true);
    f.ai.favour = {{"工", -1}, {"公", -9}, {"公式", -2}, {"公事", -30}};
    input::Output o = type(s, "nihaogongshi");
    const auto it = std::find(o.view.candidates.begin(), o.view.candidates.end(), "你好");
    CHECK(it != o.view.candidates.end());
    if (it == o.view.candidates.end()) return;
    o = s.select(o.view.page_token, static_cast<int>(it - o.view.candidates.begin()));
    CHECK(o.view.picked == "你好" && top(o) == "公式" && o.commit.empty());
    o = s.key(input::kSpace, 0);
    CHECK(o.commit == "你好公式");
    s.receipt(o.commit_id, true);
    CHECK(f.core->words().count("你好公式") == 1);
}

}  // namespace

void put(const fs::path & p, const std::string & s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}

// 短语、英文、中英混合、拆字、符号、Emoji、简繁、辅码、农历、造词工坊
struct TableFixture : Fixture {
    std::string written;
    session::PipelineSession make(const char * more = "") {   // 同一项以先写的为准
        env.config = std::make_shared<session::FlatConfig>(session::FlatConfig::parse(more + written));
        return Fixture::make();
    }
    explicit TableFixture(const std::string & name, bool shuangpin = false) : Fixture(name) {
        const fs::path d = fs::u8path(env.user_dir);
        put(d / "custom_phrase.txt", "# 注释\n好的呀\tnihao\t1\n您好\tnihao\t5\n");
        put(d / "en.dict.yaml", "name: en\nimport_tables:\n  - en_dicts/ext   # 补充\n...\nnihaos\tnihaos\nGongshi\tGongshi\nhello\thello\nhelp\thelp\nAI\tAI\neBay\teBay\n");
        put(d / "en_dicts/ext.dict.yaml", "---\n...\nhelp yourself\thelpyourself\t9\nWi-Fi\tWi-Fi\niPhone 4\tiPhone4\nC++\tC++\nDewey\tDewey\nGitHub\tGitHub\nMonday\tMonday\n");
        put(d / "en_dicts/en_gloss.txt", "# 注释\nhello\t你好\t-1.8\nmonday\t周一\t-3\n");
        put(d / "en_dicts/cn_en.txt", "好hao公\thaohaogong\nT公\tTgong\n");
        put(d / "parts.dict.yaml", "...\n好\tni'shi\t10\n号\tni'shi\t90\n公\tni\t5\n");
        put(d / "opencc/emoji.json", R"({"segmentation":{"dict":{"type":"text","file":"other.txt"}},"conversion_chain":[{"dict":{"type":"group","dicts":[{"type":"text","file":"a.txt"},{"file":"b.txt"}]}}]})");
        put(d / "opencc/a.txt", "你好\t你好 👋 🙂\n");
        put(d / "opencc/b.txt", "你好\t不该用到\n公式\t公式 🧮\n");
        put(d / "opencc/s2t.json", R"({"conversion_chain":[{"dict":{"type":"group","dicts":[{"type":"ocd2","file":"P.ocd2"},{"type":"ocd2","file":"C.ocd2"}]}}]})");
        put(d / "opencc/P.txt", "公式\t公弍\n");
        put(d / "opencc/C.txt", "公\t厷\n号\t號 号\n工\t巠\n");
        std::string text =               // 同一项以先写的为准
                "engine/translators/@5=table_translator@custom_phrase\nengine/translators/@6=table_translator@en\nengine/translators/@7=table_translator@cn_en\n"
                "engine/translators/@8=table_translator@parts\nengine/translators/@9=suzu_native_translator@lunar\n"
                "engine/filters/@6=suzu_native_slot@filter:autocap_filter\nengine/filters/@8=simplifier@trad\nengine/filters/@9=suzu_native_slot@filter:search@parts\n"
                "custom_phrase/user_dict=custom_phrase\ncustom_phrase/enable_completion=false\nen/dictionary=en\ncn_en/user_dict=en_dicts/cn_en_flypy\n"
                "parts/dictionary=parts\nparts/prefix=uU\nparts/tag=parts\nemoji/opencc_config=emoji.json\nemoji/option_name=emoji\n"
                "trad/opencc_config=s2t.json\ntrad/option_name=traditionalization\nrecognizer/patterns/parts=^uU[a-z]+$\nrecognizer/patterns/punct=^v([0-9]|10|[A-Za-z]+)$\n"
                "recognizer/patterns/gregorian_to_lunar=^N[0-9]{1,8}\nspeller/initials=ABCDEFGHIJKLMNOPQRSTUVWXYZ\nlunar=N\n"
                "punctuator/symbols/vjt/@0=↑\npunctuator/symbols/vjt/@1=⇧\n";
        text += kConfig;
        written = text;
        config = std::make_shared<session::FlatConfig>(session::FlatConfig::parse(text));
        env.config = config;
        std::vector<std::string> syl;
        for (uint16_t i = 0; i < lex->syllable_count(); i++) syl.push_back(lex->syllable(i));
        std::shared_ptr<const input::Spelling> sp = std::make_shared<input::FullPinyin>(syl);
        if (shuangpin) sp = std::make_shared<input::RuleSpelling>(syl, std::vector<std::string>{"xform/^shi$/ui/", "xform/^gong$/gs/", "xform/^hao$/hc/"}, input::RuleSpelling::Options{});
        env.tables = session::Tables::load(config, {env.user_dir, env.shared_dir, (d / "cache").u8string()}, *lex, {(d / "t.dict.yaml").u8string()}, *sp);
        core = std::make_unique<input::Core>(lex, sp, session::read_options(*config, env.tables));
    }
};
void test_tables() {
    TableFixture f("tables");
    auto s = f.make();
    input::Output o = type(s, "nihao");
    CHECK(at(o, "您好") == 0 && at(o, "好的呀") == 1 && at(o, "你好") == 2 && at(o, "👋") < 0);
    s.set_option("emoji", true);
    s.key(input::kEscape, 0);
    o = type(s, "nihao");
    CHECK(at(o, "你好") == 2 && at(o, "👋") == 3 && at(o, "🙂") == 4 && !has(o, "不该用到"));
    o = s.select(o.view.page_token, 3);
    CHECK(o.commit == "👋");
    s.receipt(o.commit_id, true);
    CHECK(f.core->words().count("你好") == 1 && f.core->words().count("👋") == 0);   // 记的是原来的词
    CHECK(top(type(s, "hello")) == "hello");
    o = s.key(input::kSpace, 0);
    s.receipt(o.commit_id, true);
    CHECK(o.commit == "hello" && f.core->words().count("hello") == 1);
    o = type(s, "hel");
    CHECK(at(o, "hello") == 0 && has(o, "help") && !has(o, "help yourself 9"));       // 用过的排前面
    s.key(input::kEscape, 0);
    CHECK(top(type(s, "Hello")) == "Hello");
    s.key(input::kEscape, 0);
    CHECK(has(type(s, "wifi"), "Wi-Fi"));
    s.key(input::kEscape, 0);
    CHECK(has(type(s, "iphonesi"), "iPhone 4") && has(s.view(), "iPhone 4"));
    s.key(input::kEscape, 0);
    CHECK(has(type(s, "cplusplus"), "C++"));
    s.key(input::kEscape, 0);
    CHECK(!has(type(s, "ai"), "AI"));                                                  // 短的大写缩写要按大写打
    s.key(input::kEscape, 0);
    CHECK(has(type(s, "AI"), "AI"));
    s.key(input::kEscape, 0);
    CHECK(has(type(s, "haohaogong"), "好hao公") && has(s.view(), "好hao公"));
    s.key(input::kEscape, 0);
    CHECK(top(type(s, "tgong")) == "T公");
    s.key(input::kEscape, 0);
    o = type(s, "uUnishi");
    CHECK(o.view.candidates == (std::vector<std::string>{"号", "好"}));
    s.key(input::kEscape, 0);
    CHECK(top(type(s, "uUni")) == "公");                                               // 正好打完的在前
    CHECK(s.key(input::kReturn, input::kControl | input::kShift).commit == "gong");
    o = type(s, "vjt");
    CHECK(o.view.candidates == (std::vector<std::string>{"↑", "⇧"}));
    CHECK(s.key(input::kReturn, input::kControl | input::kShift).commit == "〔全角〕");
    CHECK(top(type(s, "N20261222")).find("丙午") == 0);
    s.key(input::kEscape, 0);
    o = type(s, "hao`nishi");                                                           // 辅码：只留部件对得上的
    CHECK(has(o, "好") && has(o, "号") && !has(o, "毫"));
    CHECK(s.key(input::kSpace, 0).commit.size() == 3);
}

void test_traditional() {
    TableFixture f("trad");
    auto s = f.make();
    s.set_option("traditionalization", true);
    input::Output o = type(s, "gongshi");
    CHECK(top(o) == "公弍" && has(o, "厷事") && has(o, "巠时"));
    o = s.key(input::kSpace, 0);
    CHECK(o.commit == "公弍");
    s.receipt(o.commit_id, true);
    CHECK(f.core->words().count("公式") == 1 && f.core->words().count("公弍") == 0);
    std::ifstream in(fs::u8path(f.env.user_dir) / "recent_words.tsv");
    const std::string recent{std::istreambuf_iterator<char>(in), {}};
    CHECK(recent.find("公式") != std::string::npos && recent.find("弍") == std::string::npos);
    o = type(s, "hao");
    const int a = at(o, "號"), b = at(o, "号");
    CHECK(a >= 0 && b == a + 1);                                                        // 一对多的写法都列出来
    o = s.select(o.view.page_token, b);
    CHECK(o.commit == "号");
    s.receipt(o.commit_id, true);
    CHECK(f.core->words().count("号") == 1);
    s.set_option("traditionalization", false);
    CHECK(top(type(s, "gongshi")) == "公式");
}

void test_latin() {    // 中英连写：0 关，1 只认带大写的，2 大小写都认
    TableFixture f("latin");
    const auto best = [&](const char * mode, const std::string & keys) { auto s = f.make(mode); return top(type(s, keys)); };
    const char * off = "llm_rerank/mixed_mode=0\n", * both = "llm_rerank/mixed_mode=2\n";
    CHECK(best("", "nihaoHello") == "你好Hello" && best("", "nihaoAIgongshi") == "你好AI公式" && best("", "nihaoAi") == "你好AI");
    CHECK(best("", "Zylogongshi") == "Zylo公式" && best("", "nihaoeBay") == "你好eBay" && best("", "gonghElp").find("hElp") == std::string::npos);
    CHECK(best("", "nihaohello").find("hello") == std::string::npos && best(off, "nihaoHello").find("Hello") == std::string::npos);
    CHECK(best(both, "nihaohello") == "你好hello" && best(both, "hellogongshi") == "hello公式" && best(both, "nihaogongshi") == "你好公式");
    auto s = f.make();
    s.set_option("ai_rerank", true);
    f.ai.favour = {{"你好", -1}, {"你好Hello", -90}};                        // 模型给不了含英文的句子像样的分数，不能因此被挤下去
    CHECK(top(type(s, "nihaoHello")) == "你好Hello" && has(s.view(), "你好"));
    TableFixture d("latin_shuangpin", true);
    auto t = d.make();
    CHECK(has(type(t, "nihcHellogsui"), "你好Hello公式"));
}

void test_latin_fix() {    // 英文打错一键
    TableFixture f("latin_fix");
    const char * both = "llm_rerank/mixed_mode=2\n";
    const auto best = [&](const char * mode, const std::string & keys) { auto s = f.make(mode); return top(type(s, keys)); };
    for (const char * keys : {"helol", "helllo", "hellp", "hrllo"}) CHECK(best("", keys) == "hello");
    CHECK(best("llm_rerank/typo=false\n", "helol") != "hello" && best("", "hellos") != "hello" && best("", "helo") != "hello");
    for (const char * keys : {"nihap", "gongshu", "nihaog"}) CHECK(best("", keys) == best("llm_rerank/typo=false\n", keys));   // 拼音打错或没打完的照旧
    CHECK(best(both, "nihaohelol") == "你好hello" && best(both, "helolgongshi") == "hello公式" && best(both, "gongshihelolnihao") == "公式hello你好");
    CHECK(best("", "nihaohelol").find("hello") == std::string::npos);
    CHECK(best("", "gonghsi") != "Gongshi" && best(both, "nihaogonghsi").find("Gongshi") == std::string::npos);   // 更像拼音的词不当目标
    { auto t = f.make(); CHECK(!has(type(t, "deweh"), "Dewey")); }
    CHECK(best("", "gihtub") == "GitHub" && best("", "mondya") == "Monday");   // 人名也不当目标
    CHECK(best((std::string(both) + "llm_rerank/typo=false\n").c_str(), "nihaohelol").find("hello") == std::string::npos);
    auto s = f.make(both);
    input::Output o = type(s, "nihaohelol");
    o = s.key(input::kSpace, 0);
    s.receipt(o.commit_id, true);
    CHECK(o.commit == "你好hello" && f.core->words().count("helol") == 0);
    o = type(s, "helol");
    CHECK(at(o, "hello") == 0 && at(o, "helol") == 1);                     // 原样留一个，选过以后就当作认识的词
    o = s.select(o.view.page_token, 1);
    CHECK(o.commit == "helol");
    s.receipt(o.commit_id, true);
    o = type(s, "helol");
    CHECK(top(o) == "helol" && !has(o, "hello"));
}

void test_shuangpin_tables() {
    TableFixture f("shuangpin", true);
    auto s = f.make();
    CHECK(has(type(s, "hchaogs"), "好hao公"));
    s.key(input::kEscape, 0);
    CHECK(has(type(s, "uUniui"), "号") && !has(s.view(), "公"));
    s.key(input::kEscape, 0);
    CHECK(!has(type(s, "uUnishi"), "号"));
    CHECK(session::dictionary_files("en", f.env.user_dir, "").size() == 2);
}

void test_lunar() {
    CHECK(session::lunar_info("20261222") == "丙午-十一月-十四-星期二-马-冬至" && session::lunar_info("20230322") == "癸卯-闰二月-初一-星期三-兔");
    CHECK(session::lunar_info("19010101") == "庚子-十一月-十一-星期二-鼠" && session::lunar_info("21001231") == "庚申-十二月-初一-星期五-猴");
    for (const char * bad : {"20260229", "20261301", "19001231", "21010101", "2026122", "2026122x"}) CHECK(!session::lunar_info(bad));
}

void test_tool_switches() {   // 设置里关掉输入工具：识别规则一起停，字母和数字恢复原来的作用；改了立即生效
    const auto cfg = [](const std::string & more) {
        return session::FlatConfig::parse("recognizer/patterns/radical_lookup=^uU[a-z]+$\nrecognizer/patterns/unicode=^U[a-f0-9]+\n"
                                          "recognizer/patterns/email=^[a-z]+@.*$\nengine/filters/@0=suzu_native_slot@filter:search@parts\n" + more);
    };
    auto r = session::read_tool_rules(cfg(""));
    CHECK(r.recognizer.match("uUmumu") == "radical_lookup" && r.recognizer.match("U62fc") == "unicode" && r.aux_key == '`');
    r = session::read_tool_rules(cfg("suzu_tools/parts=false\nsuzu_tools/unicode=false\nsuzu_tools/parts_filter=false\n"));
    CHECK(r.recognizer.match("uUmumu").empty() && r.recognizer.match("U62fc").empty() && r.aux_key == 0);
    CHECK(r.recognizer.match("ni@hao") == "email");            // 网址、邮箱不归工具管

    TableFixture f("tool_switches");
    auto s = f.make();
    const auto set = [&](const std::string & lines) {
        std::ofstream(f.env.user_dir + "/suzu_settings.yaml") << "patch:\n" << lines;
        logic::RuntimeOverrides::notify_changed();
        s.key(input::kEscape, 0);
    };
    CHECK(has(type(s, "vjt"), "↑"));
    set("  \"suzu_tools/symbols\": false\n  \"suzu_tools/date\": false\n");
    CHECK(!has(type(s, "vjt"), "↑"));
    s.key(input::kEscape, 0);
    for (const auto & c : type(s, "rq").view.candidates) CHECK(c.compare(0, 2, "20") != 0);
    set("  \"suzu_tools/parts_filter\": false\n");
    CHECK(has(type(s, "vjt"), "↑"));
    s.key(input::kEscape, 0);
    CHECK(f.core->options().aux_key == 0);
    set("  \"suzu_tools/parts_filter\": true\n");
    type(s, "ni");
    CHECK(f.core->options().aux_key == '`');
}

void test_formula() {
    TableFixture f("formula");
    put(fs::u8path(f.env.user_dir) / "suzu_variants.yaml", "version: 1\nsets: {}\nrules:\n  - id: x\n    form: \"共识共识\"\n    spelling: \"gong shi gong shi\"\n");
    auto s = f.make();
    input::Output o = type(s, "gongshigongshi");
    const int i = at(o, "共识共识");
    CHECK(i >= 0);
    if (i < 0) return;
    o = s.select(o.view.page_token, i);
    CHECK(o.commit == "共识共识");
    s.receipt(o.commit_id, true);
    CHECK(f.core->words().count("共识共识") == 0);                                       // 变体不学习
}

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    g_dir = fs::u8path(argv[1]);
    fs::remove_all(g_dir);
    test_config();
    test_rerank();
    test_generated();
    test_generated_base();
    test_pool();
    test_receipt_and_undo();
    test_restricted();
    test_undo_before_receipt();
    test_stale_candidates();
    test_policy();
    test_switch_key_setting();
    test_key_options();
    test_keys();
    test_word_keys();
    test_partial();
    test_tables();
    test_traditional();
    test_shuangpin_tables();
    test_latin();
    test_latin_fix();
    test_lunar();
    test_tool_switches();
    test_formula();
    std::printf("%d 项失败\n", g_failed);
    return g_failed ? 1 : 0;
}
