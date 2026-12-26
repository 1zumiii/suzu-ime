// 撤回：上屏的词被删掉后，两套学习（用户词、短语、拼写习惯；最近用过、词对、选择、让位）都回到没打过它的样子，
// 内存、落盘的文件和重启后读回来的内容都要对得上。
#include <functional>
#include <iterator>
#include <sstream>

#include "logic/clock.h"
#include "logic/shared.h"
#include "session_fixture.h"

namespace {

std::string slurp(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::string dump(const input::UserWords & w) {
    std::ostringstream o;
    w.each([&](const input::WordKey & k, const input::UserWords::Record & r) { if (r.c || r.d > 0) o << k.code << ' ' << k.text << ' ' << r.c << ' ' << r.d << ' ' << r.t << '\n'; });
    for (const auto & [day, n] : w.activity()) if (n) o << day << " 学了 " << n << " 次\n";
    return o.str();
}

struct Rig {
    Fixture f;
    fs::path dir;
    int64_t ms = 0;
    std::unique_ptr<session::PipelineSession> s;
    explicit Rig(const std::string & name, const std::string & more = {}) : f(name), dir(fs::u8path(f.env.user_dir)) {
        logic::shared().pairs.reset_all();
        logic::set_clock_for_test([this] { return int64_t{1790000000} + ms / 1000; });
        f.config = std::make_shared<session::FlatConfig>(session::FlatConfig::parse(kConfig + more));
        f.env.config = f.config;
        input::Options o = session::read_options(*f.config);
        o.clock = [this] { return ms; };
        o.today = [] { return 20261226; };
        std::vector<std::string> syl;
        for (uint16_t i = 0; i < f.lex->syllable_count(); i++) syl.push_back(f.lex->syllable(i));
        f.core = std::make_unique<input::Core>(f.lex, std::make_shared<input::FullPinyin>(syl), o);
        CHECK(f.core->words().open((dir / "words.tsv").u8string(), nullptr));
        CHECK(f.core->phrases().open((dir / "phrases.tsv").u8string(), nullptr));
        CHECK(f.core->habits().open((dir / "habits.tsv").u8string()));
        f.ai.context = "随便写点什么";
        s = std::make_unique<session::PipelineSession>(*f.core, f.state, f.env);
        s->set_option("ai_rerank", true);
    }
    ~Rig() { s.reset(); logic::set_clock_for_test(nullptr); }

    uint64_t pick(const std::string & code, const std::string & text) {
        const input::Output o = type(*s, code);
        const auto & c = o.view.candidates;
        const auto at = std::find(c.begin(), c.end(), text);
        CHECK(at != c.end());
        const input::Output done = s->select(o.view.page_token, static_cast<int>(at - c.begin()));
        CHECK(done.commit == text);
        return done.commit_id;
    }
    void commit(const std::string & code, const std::string & text) {
        s->receipt(pick(code, text), true);
        ms += 800;
    }
    void back(int times = 1, int mods = 0) {
        for (int i = 0; i < times; i++) CHECK(!s->key(input::kBackspace, mods).handled);
    }
    // 两套学习现在记着什么：内存里的，和磁盘上的
    std::string memory() const { return dump(f.core->words()) + "短语\n" + dump(f.core->phrases()); }
    std::string disk() const {
        std::string out;
        for (const char * n : {"words.tsv", "phrases.tsv"}) {   // 只追加的文件，看读回来是什么
            const fs::path copy = dir / (std::string("copy-") + n);
            fs::copy_file(dir / n, copy, fs::copy_options::overwrite_existing);
            input::UserWords w;
            CHECK(w.open(copy.u8string(), nullptr));
            out += (out.empty() ? "" : "短语\n") + dump(w);
        }
        return out;
    }
    std::string files() const {
        std::string out;
        for (const char * n : {"habits.tsv", "recent_words.tsv", "recent_pairs.tsv", "recent_choices.tsv", "recent_yields.tsv"}) out += std::string("== ") + n + "\n" + slurp(dir / n);
        return out;
    }
    std::string all() const {
        CHECK(memory() == disk());
        std::string out = memory() + files();
        logic::PersonalPairs & p = logic::shared().pairs;
        std::ostringstream o;
        for (const char * a : {"你好", "公式", "公事", "攻势"})
            for (const char * b : {"你好", "公式", "公事", "攻势"})
                o << p.eff(a, b, 1790001000) << ' ' << p.choice_eff(a, "gongshi", b, 1790001000) << ' ' << p.choice_eff(a, "nihao", b, 1790001000) << '\n';
        if (const auto r = p.rival("gongshi", "公式")) o << r->word << ' ' << r->count << ' ' << r->top_count << ' ' << r->rejects << '\n';
        return out + o.str();
    }
};

void same(const std::string & got, const std::string & want, int line) {
    if (got == want) return;
    std::fprintf(stderr, "[失败] 第 %d 行：撤回后应与之前相同\n---- 现在\n%s---- 之前\n%s", line, got.c_str(), want.c_str());
    g_failed++;
}
#define SAME(got, want) same(got, want, __LINE__)

void test_rounds() {   // 打出来又删掉，来回十遍
    Rig r("rounds");
    r.commit("nihao", "你好");
    const std::string before = r.all();
    for (int i = 0; i < 10; i++) {
        r.commit("gongshi", "公事");
        CHECK(r.f.core->words().count("公事") == 1 && r.all() != before);
        r.back(2);
        SAME(r.all(), before);
        r.ms += 300;
    }
}

void test_several() {   // 连着删几个词：删到哪个撤哪个
    Rig r("several");
    r.commit("nihao", "你好");
    const std::string one = r.all();
    r.commit("gongshi", "公式");
    const std::string two = r.all();
    r.commit("nihao", "你好");
    r.back();                                    // 只删掉半个词，这次上屏也不算数
    SAME(r.all(), two);
    r.back();
    SAME(r.all(), two);
    r.back(2);
    SAME(r.all(), one);
    r.back(2);
    CHECK(r.f.core->words().count("你好") == 0 && r.f.core->phrases().size() == 0 && r.f.core->phrases().activity().empty());
    CHECK(slurp(r.dir / "recent_words.tsv").empty() && slurp(r.dir / "recent_yields.tsv").empty());
}

void test_late() {   // 两套用同一个时限
    Rig r("late");
    r.commit("nihao", "你好");
    const std::string before = r.all();
    r.commit("gongshi", "公事");
    r.ms += 5000;
    r.back(2);
    SAME(r.all(), before);
    r.commit("gongshi", "公事");
    const std::string kept = r.all();
    r.ms += 20000;
    r.back(4);                                   // 过了很久才改：选的时候没选错
    SAME(r.all(), kept);
}

void test_off() {   // 时限设为 0：两套都不撤
    Rig r("off", "recent_boost_filter/undo_seconds=0\n");
    r.commit("gongshi", "公事");
    const std::string kept = r.all();
    r.back(2);
    SAME(r.all(), kept);
}

void test_modified() {   // Option、Ctrl 加退格删一个词。修饰键自己也会送来
    for (const auto & [key, mod] : {std::pair<int, int>{0xffe3, input::kControl}, {0xffe9, input::kAlt}}) {
        Rig r(mod == input::kControl ? "ctrl" : "alt");
        r.commit("nihao", "你好");
        const std::string one = r.all();
        r.commit("gongshi", "公式");
        const std::string two = r.all();
        r.commit("gongshi", "公事");
        CHECK(!r.s->key(key, 0).handled);
        r.back(1, mod);
        SAME(r.all(), two);
        r.back(1, mod);
        SAME(r.all(), one);
    }
}

void test_host_edit() {   // Windows：空闲时的退格由前端报告删了几个字
    Rig r("host");
    r.commit("nihao", "你好");
    const std::string one = r.all();
    r.commit("gongshi", "公式");
    const std::string two = r.all();
    r.commit("gongshi", "公事");
    r.s->host_edit(logic::EditKey::Backspace, 2);
    SAME(r.all(), two);
    r.commit("gongshi", "公事");
    r.s->host_edit(logic::EditKey::Backspace, 3);
    SAME(r.all(), one);
    r.commit("gongshi", "公事");
    r.s->host_edit(logic::EditKey::Word, 1);     // Ctrl 加退格
    SAME(r.all(), one);
    r.commit("gongshi", "公事");
    const std::string kept = r.all();
    r.s->host_edit(logic::EditKey::Other, 1);    // 点过别处：之后的退格删的不是它
    r.s->host_edit(logic::EditKey::Backspace, 4);
    r.back(4);
    SAME(r.all(), kept);
}

void test_streak() {   // 误选了首选又删掉：之前连着改选的次数还在
    Rig r("streak");
    r.f.ai.favour = {{"公式", -1}, {"公事", -8}};   // 模型一直把它排在首位
    r.commit("gongshi", "公事");
    r.commit("gongshi", "公事");
    const std::string before = r.all();
    const auto rival = logic::shared().pairs.rival("gongshi", "公式");
    CHECK(rival && rival->word == "公事" && rival->rejects == 2);
    r.commit("gongshi", "公式");
    r.ms += 4000;
    r.back(2);
    SAME(r.all(), before);
}

void test_rejected() {   // 宿主没收下的上屏不在光标前面，退格删的是它前一个
    Rig r("rejected");
    r.commit("nihao", "你好");
    const std::string before = r.all();
    r.commit("gongshi", "公式");
    const std::string one = r.all();
    r.s->receipt(r.pick("gongshi", "公事"), false);
    SAME(r.all(), one);
    r.back();
    SAME(r.all(), before);
}

void test_punct() {   // 词后面跟着标点：先删掉的是标点
    Rig r("punct");
    r.commit("nihao", "你好");
    const std::string before = r.all();
    type(*r.s, "gongshi");
    const input::Output o = r.s->key(',', 0);
    CHECK(o.commit == "公式，");
    r.s->receipt(o.commit_id, true);
    const std::string kept = r.all();
    r.back();
    SAME(r.all(), kept);
    r.back();
    SAME(r.all(), before);
}

void test_early() {   // 回执还没到就连着删：各处都不学
    Rig r("early");
    r.commit("nihao", "你好");
    const std::string before = r.all();
    const uint64_t a = r.pick("gongshi", "公式"), b = r.pick("gongshi", "公事");
    r.back(4);
    r.s->receipt(a, true);
    r.s->receipt(b, true);
    CHECK(r.f.core->words().count("公式") == 0 && r.f.core->words().count("公事") == 0);
    const std::string now = r.all();
    CHECK(now.find("公") == std::string::npos || before.find("公") != std::string::npos);
}

void test_moved() {   // 中间按过方向键、回车或直接打进应用的字：不再撤
    for (const int key : std::initializer_list<int>{input::kLeft, input::kReturn, '7', input::kSpace}) {
        Rig r("moved" + std::to_string(key));
        r.commit("gongshi", "公式");
        const std::string kept = r.all();
        CHECK(!r.s->key(key, 0).handled);
        r.back(3);
        SAME(r.all(), kept);
    }
}

void test_composing() {   // 又打了几个字母再取消，光标前还是那个词
    Rig r("composing");
    r.commit("nihao", "你好");
    const std::string before = r.all();
    r.commit("gongshi", "公事");
    type(*r.s, "gong");
    r.s->key(input::kEscape, 0);
    r.back();
    SAME(r.all(), before);
}

void test_restart() {   // 删掉的不因重启又回来
    Rig r("restart");
    r.commit("nihao", "你好");
    const std::string before = r.files();
    r.commit("gongshi", "公式");
    r.commit("gongshi", "公事");
    r.back(4);
    CHECK(r.files() == before);
    logic::shared().pairs.reset_all();
    logic::PersonalPairs p;
    p.init((r.dir / "recent_pairs.tsv").u8string());
    CHECK(p.eff("你好", "公式") == 0 && p.choice_eff("你好", "gongshi", "公式") == 0 && !p.rival("gongshi", "公式"));
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    g_dir = fs::u8path(argv[1]);
    fs::remove_all(g_dir);
    const std::pair<const char *, std::function<void()>> all[] = {
        {"来回十遍", test_rounds}, {"连删几个词", test_several}, {"过了几秒", test_late}, {"关闭撤回", test_off},
        {"带修饰键", test_modified}, {"前端报告", test_host_edit}, {"连续改选", test_streak}, {"宿主拒绝", test_rejected},
        {"词后标点", test_punct}, {"回执之前", test_early}, {"光标动过", test_moved}, {"取消组合", test_composing}, {"重启", test_restart}};
    for (const auto & [name, run] : all) {
        const int was = g_failed;
        run();
        std::printf("%s  %s\n", g_failed == was ? "通过" : "失败", name);
    }
    std::printf("%d 项失败\n", g_failed);
    return g_failed ? 1 : 0;
}
