// 可以在配置里改的键：切换中英、翻页等按键绑定、选词键
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "input/session.h"

namespace fs = std::filesystem;
using namespace suzu;
using namespace suzu::input;

namespace {

int g_failed = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "[失败] 第 %d 行：%s\n", __LINE__, #x); g_failed++; } } while (0)

fs::path g_dir;

std::shared_ptr<const WordIndex> lexicon() {
    static const auto lex = [] {
        const fs::path p = g_dir / "t.dict.yaml";
        std::ofstream out(p, std::ios::binary);
        out << "---\nname: t\n...\n我\two\t500\n你\tni\t400\n好\thao\t300\n你好\tni hao\t900\n";
        const char * const yi[] = {"一", "以", "已", "意", "易", "义", "亦", "依", "医", "衣", "异", "艺", "议", "益", "译", "移", "疑", "亿"};
        int weight = 100;
        for (const char * w : yi) out << w << "\tyi\t" << weight-- << '\n';
        out.close();
        std::string err;
        auto l = WordIndex::build({p.u8string()}, &err);
        if (!l) { std::fprintf(stderr, "%s\n", err.c_str()); std::exit(2); }
        return l;
    }();
    return lex;
}

std::shared_ptr<const Spelling> pinyin() {
    std::vector<std::string> v;
    for (uint16_t i = 0; i < lexicon()->syllable_count(); i++) v.push_back(lexicon()->syllable(i));
    return std::make_shared<FullPinyin>(v);
}

Output type(Session & s, const std::string & keys) {
    Output o = s.view();
    for (char c : keys) o = s.key(static_cast<unsigned char>(c), 0);
    return o;
}

bool has(const Output & o, const std::string & t) {
    return std::find(o.view.candidates.begin(), o.view.candidates.end(), t) != o.view.candidates.end();
}

void test_switch_keys() {               // ascii_composer/switch_key 的几种写法
    const auto tap = [](Session & s, int key) { s.key(key, 0); return s.key(key, kRelease); };
    Options opt;
    opt.shift_left = SwitchStyle::Clear;
    opt.shift_right = SwitchStyle::CommitText;
    opt.caps = SwitchStyle::CommitCode;
    {
        Core core(lexicon(), pinyin(), opt);
        Session s(core);
        type(s, "nihao");
        Output o = tap(s, kShiftL);
        CHECK(!o.handled && o.commit.empty() && !o.view.policy.composing && o.view.policy.ascii);
        CHECK(!tap(s, kShiftR).view.policy.ascii);
        type(s, "nihao");
        o = tap(s, kShiftR);
        CHECK(!o.handled && o.commit == "你好" && o.commit_id && o.view.policy.ascii && !o.view.policy.composing);
        tap(s, kShiftR);
        type(s, "nihao");
        o = s.key(kCapsLock, 0);
        CHECK(!o.handled && o.commit == "nihao" && o.view.policy.ascii);
    }
    opt.shift_left = SwitchStyle::None;
    opt.shift_right = SwitchStyle::ToAscii;
    opt.caps = SwitchStyle::None;
    {
        Core core(lexicon(), pinyin(), opt);
        Session s(core);
        type(s, "ni");
        CHECK(tap(s, kShiftL).view.policy.composing && !s.view().view.policy.ascii);
        CHECK(s.key(kCapsLock, 0).view.policy.composing);
        CHECK(tap(s, kShiftR).commit == "ni" && tap(s, kShiftR).view.policy.ascii);   // 已是英文，不再切回
    }
    opt.shift_left = SwitchStyle::Inline;
    Core core(lexicon(), pinyin(), opt);
    Session s(core);
    CHECK(tap(s, kShiftL).view.policy.ascii && !tap(s, kShiftL).view.policy.ascii);   // 没在组合时就是切换
    type(s, "wo");
    Output o = tap(s, kShiftL);
    CHECK(o.view.policy.composing && !o.view.policy.ascii && o.view.candidates.empty());
    o = type(s, " A1-b,");
    CHECK(o.commit.empty() && o.view.raw == "wo A1-b," && o.view.candidates.empty() && o.view.cuts.empty());
    CHECK(s.key(kBackspace, 0).view.raw == "wo A1-b" && s.key(kLeft, 0).handled && s.key(kEnd, 0).handled);
    o = s.key(kReturn, 0);
    CHECK(o.commit == "wo A1-b" && !o.view.policy.ascii && !o.view.policy.composing);
    CHECK(has(type(s, "nihao"), "你好"));                  // 上屏后回到中文
    tap(s, kShiftL);
    CHECK(has(tap(s, kShiftL), "你好"));                   // 再按一次接着拼
    tap(s, kShiftL);
    for (int i = 0; i < 5; i++) s.key(kBackspace, 0);
    CHECK(!s.view().view.policy.composing && has(type(s, "ni"), "你"));   // 删光了也回到中文
}

void test_lone_modifiers() {            // 设置里把切换键换成别的修饰键
    Core core(lexicon(), pinyin(), {});
    Session s(core);
    const auto tap = [&](int key) { s.key(key, 0); return s.key(key, kRelease); };
    const auto ascii = [&] { return s.view().view.policy.ascii; };
    tap(kControlL), tap(kAltL);
    CHECK(!ascii());                                       // 默认只有 Shift
    for (const auto & [mod, left, right] : {std::array<int, 3>{kControl, kControlL, kControlR}, std::array<int, 3>{kAlt, kAltL, kAltR}}) {
        s.set_switch_key(mod);
        tap(kShiftL), tap(mod == kControl ? kAltL : kControlL);
        CHECK(!ascii());                                   // 原来的 Shift 不再切换
        type(s, "nihao");
        const Output o = tap(left);
        CHECK(!o.handled && o.commit == "nihao" && ascii());   // 组字时与按 Shift 一致
        s.key(right, mod);                                 // 有的宿主按下时就带着自己的掩码
        CHECK(!s.key(right, mod | kRelease).handled && !ascii());
        s.key(left, 0), s.key('c', mod);
        CHECK(!s.key(left, kRelease).handled && !ascii());     // Ctrl+C
        s.key(left, kShift), s.key(left, kRelease);
        CHECK(!ascii());                                   // 已经按着别的修饰键
        s.key(left, 0), s.key(kShiftL, mod), s.key(kShiftL, mod | kRelease), s.key(left, kRelease);
        CHECK(!ascii());
        s.key(left, kRelease);
        CHECK(!ascii());                                   // 没有按下的松开
    }
    s.set_switch_key(0);
    tap(kShiftL), tap(kShiftR), tap(kControlL), tap(kAltR);
    CHECK(!ascii());

    Options opt;                                           // 方案里关掉了 Shift，换的键照样能切
    opt.shift_left = opt.shift_right = SwitchStyle::None;
    Core off(lexicon(), pinyin(), opt);
    Session t(off);
    CHECK(t.toggle_ascii().view.policy.ascii && !t.toggle_ascii().view.policy.ascii);
    opt.shift_right = SwitchStyle::CommitText;
    Core text(lexicon(), pinyin(), opt);
    Session u(text);
    type(u, "nihao");
    CHECK(u.toggle_ascii().commit == "你好");
}

void test_bindings() {
    using B = KeyBinding;
    Options opt;
    opt.bindings = {{',', 0, kPageUp, 0, B::Paging}, {'.', 0, kPageDown, 0, B::HasMenu}, {kTab, 0, kPageDown, 0, B::HasMenu},
                    {';', 0, '2', 0, B::HasMenu}, {'n', kControl, kDown, 0, B::Composing}, {'<', kShift, kEscape, 0, B::Composing}};
    opt.punct.half = {{',', {Punct::Commit, {"，"}}}};
    Core core(lexicon(), pinyin(), opt);
    Session s(core);
    const auto press = [&](int key, int mods) {            // 宿主的预判要与实际一致
        const bool want = decide_key(s.view().view.policy, key, mods);
        const Output o = s.key(key, mods);
        CHECK(o.handled == want);
        return o;
    };
    CHECK(!press('n', kControl).handled);
    type(s, "yi");
    CHECK(press('.', 0).view.page == 1 && press(kTab, 0).view.page == 2 && press(',', 0).view.page == 1);
    CHECK(press(',', 0).view.page == 0 && press(',', 0).view.page == 0);     // 翻过页之后，在第一页也还是翻页键
    CHECK(press('n', kControl).view.highlighted == 1);
    CHECK(!press('-', 0).commit.empty());                  // 没写在配置里的不再翻页
    s.key(kEscape, 0);
    const Output o = type(s, "yi");
    CHECK(press(';', 0).commit == o.view.candidates[1]);
    type(s, "yi");
    const std::string first = s.view().view.candidates[0];
    CHECK(press(',', 0).commit == first + "，");            // 没翻过页：是标点
    type(s, "yi");
    CHECK(!press('<', kShift).view.policy.composing);

    opt.select_keys = "FDSA";
    Core other(lexicon(), pinyin(), opt);
    Session t(other);
    const std::string third = type(t, "yi").view.candidates[2];
    CHECK(t.key('S', kShift).commit == third);
    const std::string top = type(t, "yi").view.candidates[0];
    CHECK(t.key('1', 0).commit == top + "1");              // 另设了选词键，数字就是数字
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    g_dir = fs::u8path(argv[1]);
    fs::remove_all(g_dir);
    fs::create_directories(g_dir);
    test_switch_keys();
    test_lone_modifiers();
    test_bindings();
    std::printf("%d 项失败\n", g_failed);
    return g_failed ? 1 : 0;
}
