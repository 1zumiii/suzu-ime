// 手机端接口（src/mobile/host.h）：九键、整列候选、通知、用户词典管理。推理后端是假的，只写参数给出的临时目录。
#include "mobile/host.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>

#include "api/core_internal.h"
#include "backend/core_state.h"
#include "hollow/backend.h"
#include "logic/t9.h"
#include "native/ai_link.h"
#include "session/flat_config.h"

namespace fs = std::filesystem;
using namespace suzu;
using input::mobile::Host;
using input::mobile::Notice;

namespace {

int g_failures = 0;
fs::path g_fixtures;
#define CHECK(cond)                                                                            \
    do {                                                                                       \
        if (!(cond)) { std::fprintf(stderr, "%s:%d: 检查失败：%s\n", __FILE__, __LINE__, #cond); g_failures++; } \
    } while (0)

// 每次打分都超时，直到 done：之后按 favour 给高分
struct FakeAi final : logic::AiBackend {
    bool ready = false, done = false;
    std::string favour;
    long long late = 0;
    bool is_ready() override { return ready; }
    bool has_host_context() const override { return true; }
    std::optional<std::string> llm_context() override { return std::string("今天上班"); }
    bool prepare(const std::string &) override { return true; }
    long long timeouts() const override { return late; }
    logic::ScoreOutcome score(const std::string &, const std::vector<std::string> & cands, bool) override {
        logic::ScoreOutcome o;
        if (!done) { o.why = "timeout"; late++; return o; }
        o.ok = true;
        o.rank = cands;
        for (const auto & c : cands) o.scores[c] = c == favour ? -1.0 : -20.0;
        std::stable_sort(o.rank.begin(), o.rank.end(), [&](const auto & a, const auto & b) { return o.scores[a] > o.scores[b]; });
        return o;
    }
} g_ai;

void write_text(const fs::path & p, const std::string & s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}
std::string read_text(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

const char kSchema[] = R"(schema: {schema_id: mini, name: 小方案, version: "1"}
switches:
  - {name: ascii_mode, reset: 0}
  - {name: emoji}
  - {options: [a_one, b_two], states: [一, 二]}
menu: {page_size: 3}
engine:
  processors: [ascii_composer, speller, punctuator, selector, suzu_native_processor@cold_word_drop.processor]
  filters: [suzu_native_slot@filter:corrector, suzu_native_slot@filter:cold_word_drop.filter]
  translators: [punct_translator, script_translator]
punctuator:
  half_shape: {",": "，", "/": ["、", "÷"]}
  full_shape: {",": "，"}
  digit_separators: ".,"
translator: {dictionary: mini, enable_user_dict: true}
)";

void write_shared(const fs::path & dir) {
    write_text(dir / "default.yaml", "config_version: '1.0'\nschema_list:\n  - schema: mini\nswitcher:\n  save_options: [emoji]\n");
    write_text(dir / "mini.dict.yaml", "---\nname: mini\nversion: \"1\"\n...\n"
               "你\tni\t900\n米\tmi\t300\n好\thao\t900\n你好\tni hao\t800\n拟好\tni hao\t10\n泥\tni\t50\n尼\tni\t40\n呢\tni\t30\n"
               "攻势\tgong shi\t300\n公式\tgong shi\t900\n工事\tgong shi\t200\n公\tgong\t500\n是\tshi\t900\n嗨\thai\t100\n");
    write_text(dir / "mini.schema.yaml", kSchema);
}
void use_t9(const fs::path & user) {              // 与设置页写的一样
    std::string s = "patch:\n  speller/algebra:\n";
    for (const char * r : logic::t9::kAlgebra) s += std::string("    - '") + r + "'\n";
    s += std::string("  speller/alphabet: '") + logic::t9::kAlphabet + "'\n  speller/initials: '" + logic::t9::kInitials +
         "'\n  translator/keep_comments: true\n  suzu_t9/compiled: [t9]\n";
    write_text(user / "mini.custom.yaml", s);
}

struct Box {
    std::mutex mu;
    std::vector<std::pair<Notice, std::string>> notes;
    std::unique_ptr<Host> h;
    Box(const fs::path & shared, const fs::path & user) {
        h = std::make_unique<Host>(shared.u8string(), user.u8string(), "1", [this](Notice n, const std::string & v) {
            if (n == Notice::Deploy && v == "success" && h) (void)h->view();   // 前端会在通知里回头取状态
            std::lock_guard<std::mutex> lk(mu);
            notes.push_back({n, v});
        });
        CHECK(h->view().schema_id == ".default" && !h->key('a', 0) && h->dictionaries().empty() && h->input().empty());
        h->start();
        CHECK(deployed());
    }
    int count(Notice n, const std::string & v) {
        std::lock_guard<std::mutex> lk(mu);
        return static_cast<int>(std::count(notes.begin(), notes.end(), std::make_pair(n, v)));
    }
    bool wait(Notice n, const std::string & v) {
        for (int i = 0; i < 1000; i++) { if (count(n, v)) return true; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        return false;
    }
    bool deployed() { const bool ok = wait(Notice::Deploy, "success"); clear(); return ok; }
    void clear() { std::lock_guard<std::mutex> lk(mu); notes.clear(); }
    std::vector<std::string> list(size_t n = 50) { std::vector<std::string> v; for (auto & c : h->candidates(0, n)) v.push_back(c.first); return v; }
    int at(const std::string & w) { const auto v = list(); const auto it = std::find(v.begin(), v.end(), w); return it == v.end() ? -1 : static_cast<int>(it - v.begin()); }
    std::string pick(const std::string & w) { const int i = at(w); CHECK(i >= 0 && h->select(static_cast<size_t>(i))); return h->take_commit(); }
};

void test_basic(const fs::path & shared, const fs::path & user) {
    Box b(shared, user);
    Host & h = *b.h;
    CHECK(h.view().schema_id == "mini" && h.view().schema_name == "小方案");
    CHECK(h.keys("nihao") && h.input() == "nihao" && h.caret() == 5 && h.view().preedit == "ni hao");
    const auto all = h.candidates(0, 100);
    CHECK(all.size() > 5 && all[0].first == "你好" && h.highlighted() == 0);
    CHECK(h.candidates(2, 2).size() == 2 && h.candidates(2, 2)[0] == all[2] && h.candidates(100, 5).empty());
    CHECK(!h.select(1000) && h.input() == "nihao");
    // 展开面板里靠后的候选：只选了前一段，后面的接着选
    CHECK(b.pick("泥").empty() && h.view().preedit == "泥hao" && h.input() == "nihao");
    CHECK(b.pick("好") == "泥好" && h.input().empty() && h.highlighted() == -1);
    CHECK(h.take_commit().empty());
    // 翻页与页外的高亮
    h.keys("ni");
    CHECK(h.page(false) && h.highlighted() == 3 && h.page(true) && h.highlighted() == 0);
    CHECK(h.commit() && h.take_commit() == "你" && h.input().empty());
    CHECK(!h.commit() && !h.page(false));
    h.keys("nihao");
    h.set_caret(2);
    CHECK(h.caret() == 2 && b.list()[0] == "你");
    CHECK(h.keys("{BackSpace}{BackSpace}") && h.input() == "hao" && h.caret() == 0);
    CHECK(h.keys("{BackSpace}") && h.input() == "ha" && h.caret() == 2);   // 光标前删空了：接着从末尾删
    CHECK(h.keys("{Escape}gongshi") && h.input() == "gongshi" && b.list()[0] == "公式");
    CHECK(!h.keys("{NoSuchKey}a") && h.input() == "gongshi");
    CHECK(h.keys("{BackSpace}{BackSpace}{BackSpace}") && h.input() == "gong");
    h.clear();
    CHECK(h.input().empty() && h.view().candidates.empty());
    // 用快捷键切换的开关也要通知；直接设置的总是通知
    b.clear();
    CHECK(h.key(0xffe1, 0) == false);
    h.key(0xffe1, 1 << 30);
    CHECK(h.option("ascii_mode") && b.count(Notice::Option, "ascii_mode") == 1);
    h.set_option("ascii_mode", false);
    h.set_option("ascii_mode", false);
    CHECK(b.count(Notice::Option, "!ascii_mode") == 2);
    // 组着字切到英文：编码原样上屏
    h.keys("ni");
    h.set_option("ascii_mode", true);
    CHECK(h.take_commit() == "ni" && h.input().empty());
    h.set_option("ascii_mode", false);
    // 记住的开关
    h.set_option("emoji", true);
    // 配置
    const auto c = h.config("mini");
    CHECK(c && c->get_int("menu/page_size") == 3 && c->get_list("switches/@2/options").size() == 2 && c->get_string("switches/@2/options/@1") == "b_two");
    CHECK(c && c->list_paths("switches") == (std::vector<std::string>{"switches/@0", "switches/@1", "switches/@2"}) && c->list_paths("menu").empty());
    CHECK(h.config("default") && h.config("default")->get_list("switcher/save_options").size() == 1 && !h.config("nothing"));
    // 重新准备：什么都没改也有结果；改了词典要等组字结束再换，保留输入
    h.start();
    CHECK(b.wait(Notice::Deploy, "start") && b.deployed());
    h.keys("ni");
    write_text(user / "mini.dict.yaml", read_text(shared / "mini.dict.yaml") + "昵好\tni hao\t9999\n");
    h.start();
    CHECK(h.input() == "ni");
    h.clear();
    CHECK(b.wait(Notice::Schema, "mini/小方案") && b.deployed());
    CHECK(h.keys("nihao"));
    CHECK(b.at("昵好") >= 0 && b.at("昵好") < b.at("你好"));
    CHECK(h.option("emoji"));
    h.clear();
    // 没有人要求重新准备、只是文件变了：自己换上，不报部署结果
    b.clear();
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    write_text(user / "mini.dict.yaml", read_text(shared / "mini.dict.yaml") + "倪好\tni hao\t9999\n");
    h.keys("a{Escape}");
    CHECK(b.wait(Notice::Schema, "mini/小方案") && b.count(Notice::Deploy, "success") == 0);
    CHECK(h.keys("nihao") && b.at("倪好") >= 0 && b.at("昵好") < 0);
    h.clear();
    // 模拟还原备份后文件名、大小和时间完全相同，只有显式重建才能看到新内容。
    const auto path = user / "mini.dict.yaml";
    const auto time = fs::last_write_time(path);
    write_text(path, read_text(shared / "mini.dict.yaml") + "昵好\tni hao\t9999\n");
    fs::last_write_time(path, time);
    b.clear();
    h.start();
    CHECK(b.deployed() && h.keys("nihao") && b.at("倪好") >= 0);
    h.clear();
    h.start(true);
    CHECK(b.deployed() && h.keys("nihao") && b.at("昵好") >= 0 && b.at("倪好") < 0);
    h.clear();
}

void test_t9(const fs::path & shared, const fs::path & user) {
    use_t9(user);
    Box b(shared, user);
    Host & h = *b.h;
    CHECK(h.keys("64426") && h.input() == "64426" && h.view().preedit == "64 426");
    auto all = h.candidates(0, 50);
    CHECK(!all.empty() && all[0].first == "你好" && all[0].second == "ni hao");     // 键盘靠注释里的拼音显示编码
    CHECK(b.at("你") > 0 && b.at("米") > 0 && all[static_cast<size_t>(b.at("米"))].second == "mi");
    // 拼音栏选了音节：换成字母，后面仍是数字
    CHECK(h.keys("{Escape}mi426") && h.input() == "mi426" && b.at("你") < 0 && b.at("米") >= 0 && b.at("你好") < 0);
    CHECK(h.view().preedit == "mi 426");
    // 先选前一段
    CHECK(h.keys("{Escape}64426") && b.pick("米").empty() && h.view().preedit == "米426" && b.pick("好") == "米好");
    CHECK(h.keys("64426{BackSpace}{BackSpace}") && h.input() == "644");
    CHECK(h.keys("{BackSpace}{BackSpace}{BackSpace}") && h.input().empty());
    // 分词键、简拼、没打完
    CHECK(h.keys("64'426") && b.at("你好") >= 0 && b.at("米好") >= 0);
    CHECK(h.keys("{Escape}64") && b.at("你") >= 0 && b.at("米") >= 0 && h.keys("{Escape}644") && b.at("你好") >= 0);
    CHECK(h.keys("{Escape}46647") && b.at("公式") == 0);
    CHECK(h.keys("{Escape}gongshi") && b.at("公式") == 0);                          // 26 键照常
    // 首选按空格、标点接在后面
    CHECK(h.keys(" ") && h.take_commit() == "公式");
    CHECK(h.keys("64426,") && h.take_commit() == "米好，");           // 上面学到的
    // 选标点时、数字后面的分隔符之后，数字键仍是拼音
    CHECK(h.keys("/64") && h.take_commit() == "、" && h.input() == "64");
    h.clear();
    CHECK(h.keys("426{Return}") && h.take_commit() == "426" && h.keys(".64") && h.input() == "64");
    h.take_commit();
    h.clear();
    h.set_option("ascii_mode", true);
    CHECK(!h.key('6', 0));
    h.set_option("ascii_mode", false);
    h.set_option("full_shape", true);
    CHECK(h.key('6', 0) && h.input() == "6");
    h.clear();
    h.set_option("full_shape", false);
    // 学到的词按读音记，九键与全拼共用
    CHECK(h.keys("64426") && b.pick("拟好") == "拟好" && h.keys("nihao") && b.at("拟好") == 0);
    h.clear();
    CHECK(h.keys("64426") && b.at("拟好") >= 0 && b.at("拟好") < b.at("你好"));
    h.clear();
}

void test_actions(const fs::path & shared, const fs::path & user) {
    Box b(shared, user);
    Host & h = *b.h;
    h.keys("gongshi");
    CHECK(b.pick("工事") == "工事" && h.keys("gongshi") && b.at("工事") == 0);
    // 长按菜单
    CHECK(h.act(static_cast<size_t>(b.at("攻势")), "hide") && b.at("攻势") < 0);
    CHECK(!h.act(99, "hide") && !h.act(0, "什么都不是"));
    // 删掉学到的词，进小黑屋，再恢复
    CHECK(h.forget(static_cast<size_t>(b.at("工事"))) && b.at("工事") > 0);
    h.clear();
    CHECK(h.deleted_words("", 0, 10).find("工事") != std::string::npos);
    CHECK(h.restore_deleted("mini", "gong shi", "工事").find("\"restored\":true") != std::string::npos);
    CHECK(h.deleted_words("gong", 0, 10).find("工事") == std::string::npos);
    // 刚上屏就退格：撤回
    h.keys("nihao");
    CHECK(b.pick("拟好") == "拟好" && !h.key(0xff08, 0) && h.keys("nihao") && b.at("拟好") > 0);
    h.clear();
    h.host_edit(1, 2);
}

void test_late(const fs::path & shared, const fs::path & user) {
    g_ai.ready = true;
    g_ai.done = false;
    Box b(shared, user);
    Host & h = *b.h;
    h.set_option("ai_rerank", true);
    h.keys("gongshi");
    CHECK(b.at("公式") == 0);
    const uint64_t q = h.late();
    CHECK(q != 0 && !h.refresh(q + 1));
    g_ai.done = true;
    g_ai.favour = "工事";
    CHECK(h.refresh(q) && b.at("工事") == 0 && h.late() == 0);
    CHECK(!h.refresh(q));                                         // 已经重排过
    g_ai.done = false;
    h.keys("{Escape}nihao");
    const uint64_t old = h.late();
    CHECK(old != 0);
    h.keys("{BackSpace}o");                                       // 编码一样，但不是同一次查询
    CHECK(h.input() == "nihao" && !h.refresh(old));
    h.page(false);
    CHECK(!h.refresh(h.late()));                                  // 用户在看后面的候选
    h.clear();
    CHECK(h.late() == 0);
    g_ai = FakeAi();
}

// 按键排队时先不等模型：手停下来通知补排，空格上屏前先补排，数字照眼前的候选选
void test_behind(const fs::path & shared, const fs::path & user) {
    struct Events {
        std::mutex mu;
        std::string token;
        static void on(void * self, SuzuEventType type, SuzuSession *, const char * detail) {
            auto & e = *static_cast<Events *>(self);
            std::lock_guard<std::mutex> lk(e.mu);
            if (type == SUZU_EVENT_CANDIDATES_STALE) e.token = detail;
        }
        int take() { std::lock_guard<std::mutex> lk(mu); return std::atoi(std::exchange(token, {}).c_str()); }
        int wait() { for (int i = 0; i < 200; i++) { if (const int t = take()) return t; std::this_thread::sleep_for(std::chrono::milliseconds(5)); } return 0; }
    } events;
    g_ai.ready = g_ai.done = true;
    g_ai.favour = "工事";
    SuzuCore c;
    c.shared_data_dir = shared.u8string();
    c.user_data_dir = user.u8string();
    c.events = std::make_unique<input::EventQueue>(&Events::on, &events);
    c.rime.reset(new input::RimeCoreState());
    input::RimeCoreState * st = c.rime.get();
    st->core = &c;
    SuzuSession box;
    const std::string app;
    const input::hollow::Host host{&box, app, false};
    input::RimeSessionState ss;
    input::hollow::start(st);
    input::hollow::wait_ready(st);
    input::SnapshotData d;
    const auto cmd = [&](int32_t what, int32_t arg) {
        std::lock_guard<std::mutex> lk(st->rime_mu);
        return input::hollow::command(st, &ss, host, what, nullptr, arg, d) == SUZU_OK && d.handled;
    };
    const auto type = [&](const std::string & keys, int late) {
        for (char k : keys) {
            if (late) CHECK(cmd(SUZU_CMD_KEY_LATE, late));
            std::lock_guard<std::mutex> lk(st->rime_mu);
            d = input::hollow::process_key(st, &ss, host, static_cast<unsigned char>(k), 0);
        }
    };
    const auto top = [&] { return d.candidates.empty() ? std::string() : d.candidates[0].text; };
    { std::lock_guard<std::mutex> lk(st->rime_mu); CHECK(input::hollow::set_option(st, &ss, "ai_rerank", true, d) == SUZU_OK); }

    type("gongshi", 0);
    CHECK(top() == "工事" && events.take() == 0);
    CHECK(cmd(SUZU_CMD_CLEAR_COMPOSITION, 0));
    type("gongshi", 100);
    CHECK(top() == "公式");
    input::rime_core_on_late_result(st);                          // 后台的旧任务算完：还在打，不补排
    CHECK(events.take() == 0);
    const int token = events.wait();
    CHECK(token && !cmd(SUZU_CMD_REFRESH, token + 1) && cmd(SUZU_CMD_REFRESH, token) && top() == "工事");
    CHECK(!cmd(SUZU_CMD_REFRESH, token) || top() == "工事");
    CHECK(cmd(SUZU_CMD_CLEAR_COMPOSITION, 0));

    type("gongshi", 100);
    type(" ", 100);
    CHECK(d.commit_text && *d.commit_text == "工事");
    type("gongshi", 100);
    const std::string seen = d.candidates.size() > 1 ? d.candidates[1].text : "";
    type("2", 100);
    CHECK(d.commit_text && *d.commit_text == seen);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(events.take() == 0 || !d.composing);                    // 已经上屏，晚到的通知不起作用
    CHECK(!cmd(SUZU_CMD_KEY_LATE, -1));
    input::hollow::shutdown(st);
    c.events->stop();
    g_ai = FakeAi();
}

void test_dictionaries(const fs::path & shared, const fs::path & user) {
    fs::create_directories(user);
    fs::copy(g_fixtures / "mini.userdb", user / "old_name.userdb");
    {
        Box b(shared, user);
        Host & h = *b.h;
        CHECK(h.dictionaries() == std::vector<std::string>{"mini"});
        const fs::path text = user / "out.txt";
        const int before = h.export_text("mini", text.u8string());
        CHECK(before == 0);
        const int old = h.import_old("old_name");
        CHECK(old > 0 && h.import_old("missing") == -1);
        CHECK(h.export_text("mini", text.u8string()) > 0 && h.export_text("melt", text.u8string()) == -1);
        write_text(user / "in.txt", "# 注释\n公事\tgong shi\t7\r\n坏行\n公式\tgong shi\n");
        CHECK(h.import_text("mini", (user / "in.txt").u8string()) == 2);
        CHECK(h.keys("gongshi") && b.at("公事") == 0);
        h.clear();
        CHECK(h.export_text("mini", text.u8string()) > 0 && read_text(text).find("公事\tgong shi\t7\n") != std::string::npos);
        // 备份写到同步目录，另一台设备能并入
        CHECK(h.backup("mini"));
        b.clear();
        CHECK(h.sync() && b.deployed());
    }
    fs::path snapshot;
    for (const auto & e : fs::recursive_directory_iterator(user / "sync")) if (e.path().filename() == "mini.userdb.txt") snapshot = e.path();
    CHECK(!snapshot.empty());
    const fs::path other = user.parent_path() / "other";
    Box b(shared, other);
    CHECK(b.h->restore(snapshot.u8string()) > 0 && b.h->restore((user / "in.txt").u8string()) == -1);
    CHECK(b.h->keys("gongshi") && b.at("公事") == 0);
}

// 用户目录里的方案写坏了：用内置的，照样能打字，并告诉前端没成功
void test_broken(const fs::path & shared, const fs::path & user) {
    write_text(user / "mini.schema.yaml", "schema: {schema_id: mini\nengine: [\n");
    std::mutex mu;
    std::vector<std::string> got;
    Host h(shared.u8string(), user.u8string(), "1", [&](Notice n, const std::string & v) {
        std::lock_guard<std::mutex> lk(mu);
        if (n == Notice::Deploy) got.push_back(v);
    });
    h.start();
    CHECK(h.keys("nihao") && !h.candidates(0, 1).empty() && h.candidates(0, 1)[0].first == "你好");
    for (int i = 0; i < 400; i++) { { std::lock_guard<std::mutex> lk(mu); if (!got.empty()) break; } std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    std::lock_guard<std::mutex> lk(mu);
    CHECK(got == std::vector<std::string>{"failure"} && !h.error().empty());
}

}  // namespace

namespace suzu::input::native {
logic::AiBackend & ai_backend() { return g_ai; }
void ai_set_log_dir(const std::string &) {}
}  // namespace suzu::input::native

int main(int argc, char ** argv) {
    if (argc < 3) { std::fprintf(stderr, "用法：%s <临时目录> <样本目录>\n", argv[0]); return 2; }
    const fs::path root = fs::u8path(argv[1]);
    g_fixtures = fs::u8path(argv[2]);
    std::error_code ec;
    fs::remove_all(root, ec);
    struct Case { const char * name; void (*run)(const fs::path &, const fs::path &); };
    for (const Case & c : {Case{"basic", test_basic}, {"t9", test_t9}, {"actions", test_actions}, {"late", test_late}, {"behind", test_behind},
                           {"dictionaries", test_dictionaries}, {"broken", test_broken}}) {
        const int before = g_failures;
        write_shared(root / c.name / "shared");
        c.run(root / c.name / "shared", root / c.name / "user");
        std::printf("%s %s\n", g_failures == before ? "通过" : "失败", c.name);
        std::fflush(stdout);
    }
    if (!g_failures) fs::remove_all(root, ec);
    return g_failures ? 1 : 0;
}
