// 新引擎接在 suzu_core.h 后面的行为（ime-136）。只写参数给出的临时目录，不需要模型。
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "suzu_core.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
#define CHECK(cond)                                                                            \
    do {                                                                                       \
        if (!(cond)) { std::fprintf(stderr, "%s:%d: 检查失败：%s\n", __FILE__, __LINE__, #cond); g_failures++; } \
    } while (0)

void write_text(const fs::path & p, const std::string & s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}
std::string read_text(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
void use_engine(const char * name) {
#if defined(_WIN32)
    _putenv_s("SUZU_ENGINE", name);
#else
    setenv("SUZU_ENGINE", name, 1);
#endif
}

void write_shared(const fs::path & dir, const std::string & extra_words = "") {
    write_text(dir / "default.yaml", "config_version: '1.0'\nschema_list:\n  - schema: mini\nmenu:\n  page_size: 5\n"
               "switcher:\n  save_options: [ascii_punct, traditionalization, emoji, full_shape]\n");
    write_text(dir / "suzu.yaml", "config_version: '1.0'\napp_options:\n  com.example.term:\n    ascii_mode: true\n");
    write_text(dir / "mini.dict.yaml", "---\nname: mini\nversion: \"1\"\nsort: by_weight\n...\n"
               "你\tni\t900\n好\thao\t900\n你好\tni hao\t800\n拟好\tni hao\t10\n攻势\tgong shi\t300\n公式\tgong shi\t900\n"
               "工事\tgong shi\t200\n公\tgong\t500\n是\tshi\t900\n" + extra_words);
    write_text(dir / "mini.schema.yaml", R"(schema: {schema_id: mini, name: 小方案, version: "1"}
switches:
  - {name: ascii_mode, reset: 0}
  - {name: emoji, reset: 1}
menu: {page_size: 5}
engine:
  processors: [ascii_composer, speller, punctuator, selector, navigator, express_editor]
  segmentors: [ascii_segmentor, abc_segmentor, punct_segmentor, fallback_segmentor]
  translators: [punct_translator, script_translator]
speller: {alphabet: zyxwvutsrqponmlkjihgfedcba, delimiter: " '"}
punctuator:
  half_shape: {"/": "、", ",": "，"}
  full_shape: {"/": "、", ",": "，"}
translator: {dictionary: mini, enable_user_dict: true}
llm_rerank: {enabled: false}
)");
}

struct Snap {
    bool ok = false, handled = false, composing = false, ascii = false;
    std::string commit, preedit, preview, raw, schema;
    int caret = 0, sel_start = 0, sel_end = 0, page = 0;
    uint64_t token = 0, commit_id = 0;
    std::vector<std::string> cands;
    bool has(const std::string & w) const { for (const auto & c : cands) if (c == w) return true; return false; }
    int at(const std::string & w) const { for (size_t i = 0; i < cands.size(); i++) if (cands[i] == w) return (int)i; return -1; }
};
Snap take(SuzuStatus st, const SuzuSnapshot * p) {
    Snap s;
    if (st != SUZU_OK || !p) return s;
    s.ok = true;
    s.handled = p->handled;
    s.composing = p->composing;
    s.ascii = p->ascii_mode;
    s.commit = p->commit_text ? p->commit_text : "";
    s.preedit = p->preedit;
    s.preview = p->commit_preview ? p->commit_preview : "";
    s.raw = p->raw_input ? p->raw_input : "";
    s.schema = p->schema_name;
    s.caret = p->preedit_caret;
    s.sel_start = p->preedit_sel_start;
    s.sel_end = p->preedit_sel_end;
    s.page = (int)p->page_no;
    s.token = p->page_token;
    s.commit_id = p->commit_id;
    for (uint32_t i = 0; i < p->candidate_count; i++) s.cands.push_back(p->candidates[i].text);
    suzu_snapshot_release(p);
    return s;
}

class Box {   // 一个核心与若干输入框
public:
    Box(const fs::path & shared, const fs::path & user) {
        const std::string sd = shared.u8string(), ud = user.u8string(), ld = (user / "logs").u8string();
        SuzuCoreConfig cfg;
        SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
        cfg.shared_data_dir = sd.c_str();
        cfg.user_data_dir = ud.c_str();
        cfg.log_dir = ld.c_str();
        cfg.app_name = "rime.suzu.test.hollow";
        if (suzu_core_create(&cfg, &core) != SUZU_OK) return;
        wait();
        suzu_core_ai_set_enabled(core, false);
        open();
    }
    ~Box() {
        suzu_session_destroy(s);
        suzu_core_destroy(core);
    }
    void open(const char * app = nullptr, bool secure = false) {
        suzu_session_destroy(s);
        s = nullptr;
        suzu_session_create(core, &s);
        activate(app, secure);
    }
    Snap activate(const char * app = nullptr, bool secure = false) {
        SuzuHostInfo h;
        SUZU_STRUCT_INIT(SuzuHostInfo, h);
        h.app_id = app;
        h.secure_input = secure;
        const SuzuSnapshot * p = nullptr;
        const SuzuStatus st = suzu_session_activate(s, &h, &p);
        return take(st, p);
    }
    Snap key(int k, int mods = 0) { const SuzuSnapshot * p = nullptr; const SuzuStatus st = suzu_session_process_key(s, k, mods, &p); return take(st, p); }
    Snap type(const std::string & t) { Snap r; for (char c : t) r = key(c); return r; }
    Snap cmd(int c, int arg = 0) { const SuzuSnapshot * p = nullptr; const SuzuStatus st = suzu_session_command(s, c, arg, &p); return take(st, p); }
    Snap on_page(int c, uint64_t t, int i) { const SuzuSnapshot * p = nullptr; const SuzuStatus st = suzu_session_page_command(s, c, t, i, &p); return take(st, p); }
    Snap blur() { const SuzuSnapshot * p = nullptr; const SuzuStatus st = suzu_session_deactivate(s, &p); return take(st, p); }
    Snap view() { const SuzuSnapshot * p = nullptr; const SuzuStatus st = suzu_session_snapshot(s, &p); return take(st, p); }
    Snap pick(const std::string & code, const std::string & word) {
        const Snap v = type(code);
        const int i = v.at(word);
        CHECK(i >= 0);
        return on_page(SUZU_CMD_SELECT, v.token, i);
    }
    std::string diag() { char * j = nullptr; suzu_core_diagnostics_json(core, &j); std::string r = j ? j : ""; suzu_string_free(j); return r; }
    std::string deleted(const char * q = "") { char * j = nullptr; suzu_core_deleted_words_list_json(core, q, 0, 0, &j); std::string r = j ? j : ""; suzu_string_free(j); return r; }
    void wait() {   // 部署完、引擎也准备好
        for (int i = 0; i < 2000; i++) {
            if (!suzu_core_is_maintaining(core) && suzu_core_deploy_state(core) != SUZU_DEPLOY_RUNNING && diag().find("\"loading\":true") == std::string::npos) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(!"等待部署超时");
    }
    template <class F> bool until(F && f) {
        for (int i = 0; i < 1000; i++) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        return false;
    }
    SuzuCore * core = nullptr;
    SuzuSession * s = nullptr;
};

constexpr int kCtrl = 1 << 2, kShift = 1 << 0;
constexpr int kEsc = 0xff1b, kBack = 0xff08, kReturn = 0xff0d, kSpace = 0x20;

void test_view(const fs::path & shared, const fs::path & user) {
    Box b(shared, user);
    CHECK(b.diag().find("\"engine\":\"hollow\"") != std::string::npos);
    Snap v = b.type("nihao");
    CHECK(v.handled && v.composing && v.schema == "小方案" && v.token != 0);
    CHECK(v.preedit == "ni hao" && v.raw == "nihao" && v.caret == 6 && v.sel_start == 0 && v.sel_end == 6);
    CHECK(!v.cands.empty() && v.cands[0] == "你好" && v.preview == "你好");
    v = b.cmd(SUZU_CMD_SET_CARET, 2);
    CHECK(v.preedit == "ni hao" && v.caret <= 3 && v.caret >= 2 && v.cands[0] == "你");
    v = b.cmd(SUZU_CMD_SELECT, 0);                                // 光标前选完，接着选后面的
    CHECK(v.commit.empty() && v.preedit == "你hao" && v.sel_start == 1 && v.caret == 4 && v.raw == "nihao");
    v = b.cmd(SUZU_CMD_SET_CARET, 4);
    CHECK(v.caret == 3);                                          // 位置按整段编码计：第 4 个字节在 ha 之后
    v = b.cmd(SUZU_CMD_CLEAR_COMPOSITION);
    CHECK(!v.composing && v.preedit.empty() && v.cands.empty() && v.commit.empty());
    v = b.type("/");
    CHECK(v.commit == "、");
    // 失去焦点、点到别处：上屏高亮的候选，与旧引擎相同
    b.type("nihao");
    CHECK(b.blur().commit == "你好");
    b.activate();
    b.type("nihao");
    v = b.cmd(SUZU_CMD_COMMIT_COMPOSITION);
    CHECK(v.commit == "你好" && !v.composing);
    CHECK(b.view().commit.empty());                               // 上屏文字只给一次
    // 旧页的点击不落到新词上
    const Snap old = b.type("ni");
    b.type("hao");
    v = b.on_page(SUZU_CMD_SELECT, old.token, 0);
    CHECK(!v.handled && v.commit.empty() && v.composing);
    b.key(kEsc);
    const SuzuSnapshot * p = nullptr;
    CHECK(suzu_session_page_command(b.s, SUZU_CMD_PAGE_UP, 1, 0, &p) == SUZU_E_INVALID_ARGUMENT);
    // 按应用的选项；中英文状态跨输入框保持
    CHECK(b.activate("com.example.term").ascii);
    CHECK(!b.key('a').handled);
}

void test_learning(const fs::path & shared, const fs::path & user) {
    {
        Box b(shared, user);
        CHECK(b.type("gongshi").cands[0] == "公式");
        b.key(kEsc);
        // 受限输入框里选的词不学
        b.open(nullptr, true);
        CHECK(b.pick("gongshi", "工事").commit == "工事");
        b.blur();
        b.open();
        CHECK(b.type("gongshi").cands[0] == "公式");
        b.key(kEsc);
        // 宿主说没上成：不学
        Snap v = b.pick("gongshi", "工事");
        CHECK(v.commit_id != 0);
        CHECK(suzu_session_commit_result(b.s, v.commit_id, false) == SUZU_OK);
        CHECK(b.type("gongshi").cands[0] == "公式");
        b.key(kEsc);
        // 不回报：下一次操作视为成功
        b.pick("gongshi", "攻势");
        CHECK(b.type("gongshi").cands[0] == "攻势");
        b.key(kEsc);
        // 刚上屏就退格：撤回
        b.pick("gongshi", "工事");
        CHECK(!b.key(kBack).handled);
        CHECK(b.type("gongshi").cands[0] == "攻势");
        b.key(kEsc);
        b.pick("gongshi", "工事");                                 // 没有后续操作就退出，也要记下
    }
    Box b(shared, user);
    const Snap v = b.type("gongshi");
    CHECK(v.at("工事") >= 0 && v.at("工事") < v.at("公式"));
    CHECK(v.at("攻势") < v.at("公式"));
}

void test_deleted(const fs::path & shared, const fs::path & user) {
    Box b(shared, user);
    b.pick("nihao", "拟好");
    Snap v = b.type("nihao");
    CHECK(v.cands[0] == "拟好");
    v = b.on_page(SUZU_CMD_FORGET, v.token, 0);
    CHECK(v.handled);
    b.key(kEsc);
    CHECK(b.deleted("ni hao").find("\"text\":\"拟好\"") != std::string::npos);
    CHECK(b.deleted("nihao").find("\"total\":1") != std::string::npos);
    CHECK(b.deleted("不存在").find("\"total\":0") != std::string::npos);
    char * j = nullptr;
    CHECK(suzu_core_deleted_word_restore_json(b.core, "mini", "ni hao", "拟好", &j) == SUZU_OK);
    suzu_string_free(j);
    CHECK(b.deleted().find("拟好") == std::string::npos);
    CHECK(b.type("nihao").cands[0] == "拟好");
    CHECK(suzu_core_deleted_word_restore_json(b.core, "mini", "ni hao", "没有", &j) == SUZU_E_NOT_FOUND);
    suzu_string_free(j);
}

int count_of(const std::string & text, const std::string & word) {   // 用户词文件里最后一次写下的次数
    int n = 0;
    for (size_t p = text.find("\t" + word + "\t"); p != std::string::npos; p = text.find("\t" + word + "\t", p + 1))
        n = std::atoi(text.c_str() + p + word.size() + 2);
    return n;
}

void test_import(const fs::path & shared, const fs::path & user) {
    use_engine("rime");
    {
        Box b(shared, user);
        CHECK(b.diag().find("\"engine\":\"rime\"") != std::string::npos);
        for (int i = 0; i < 3; i++) b.cmd(SUZU_CMD_SELECT, b.type("gongshi").at("攻势"));
        b.cmd(SUZU_CMD_SELECT, b.type("nihao").at("拟好"));
        b.type("nihao");
        b.cmd(SUZU_CMD_FORGET, 0);
        b.key(kEsc);
    }
    std::string before;
    for (const auto & e : fs::directory_iterator(user / "mini.userdb")) before += e.path().filename().u8string() + read_text(e.path());
    use_engine("hollow");
    const fs::path words = user / "suzu" / "mini.words.tsv";
    {
        Box b(shared, user);
        CHECK(b.diag().find("\"imported\":2") != std::string::npos);
        CHECK(b.type("gongshi").cands[0] == "攻势");
        b.key(kEsc);
        CHECK(b.deleted().find("拟好") != std::string::npos);
        CHECK(count_of(read_text(words), "攻势") == 3 && count_of(read_text(words), "拟好") < 0);
        b.pick("gongshi", "攻势");
    }
    std::string after;
    for (const auto & e : fs::directory_iterator(user / "mini.userdb")) after += e.path().filename().u8string() + read_text(e.path());
    CHECK(before == after);                                        // 旧词库一个字节都没动
    CHECK(!fs::exists(user / "suzu" / "import"));
    { Box b(shared, user); CHECK(b.diag().find("\"imported\":0") != std::string::npos); }
    CHECK(count_of(read_text(words), "攻势") == 4);                 // 没变过的旧词库不重复导入
    // 回退到旧引擎用一阵再切回来：只补上多出来的
    use_engine("rime");
    {
        Box b(shared, user);
        CHECK(b.type("gongshi").cands[0] == "攻势");
        b.key(kEsc);
        for (int i = 0; i < 2; i++) b.cmd(SUZU_CMD_SELECT, b.type("gongshi").at("工事"));
    }
    use_engine("hollow");
    { Box b(shared, user); }
    CHECK(count_of(read_text(words), "工事") == 2 && count_of(read_text(words), "攻势") == 4);
}

void test_sync(const fs::path & shared, const fs::path & user) {
    Box b(shared, user);
    b.pick("gongshi", "攻势");
    write_text(user / "sync" / "peer-1" / "mini.userdb.txt",
               "# Rime user dictionary\n#@/db_name\tmini\n#@/db_type\tuserdb\n#@/rime_version\t1.18.0\n#@/tick\t40\n#@/user_id\tpeer-1\n"
               "ni hao \t拟好\tc=7 d=3 t=40\ngong shi \t工事\tc=-2 d=0.1 t=12\n");
    CHECK(suzu_core_sync_user_data(b.core) == SUZU_OK);
    fs::path own;
    CHECK(b.until([&] {
        if (suzu_core_is_maintaining(b.core)) return false;
        for (const auto & d : fs::directory_iterator(user / "sync")) if (d.path().filename() != "peer-1" && fs::exists(d.path() / "mini.userdb.txt")) own = d.path() / "mini.userdb.txt";
        return !own.empty();
    }));
    const std::string mine = read_text(own);
    CHECK(mine.find("gong shi \t攻势\tc=1 ") != std::string::npos && mine.find("ni hao \t拟好\tc=7 ") != std::string::npos);
    CHECK(mine.find("工事\tc=-2 ") != std::string::npos && mine.find("#@/db_type\tuserdb\n") != std::string::npos);
    CHECK(b.type("nihao").cands[0] == "拟好");
    b.key(kEsc);
}

void test_redeploy(const fs::path & shared, const fs::path & user) {
    Box b(shared, user);
    CHECK(!b.type("nihao").has("泥号"));
    write_shared(shared, "泥号\tni hao\t5000\n");
    CHECK(suzu_core_deploy(b.core, true) == SUZU_OK);
    CHECK(b.until([&] { return suzu_core_deploy_state(b.core) != SUZU_DEPLOY_RUNNING && !suzu_core_is_maintaining(b.core); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(b.view().composing);                                     // 组字中不换引擎，打到一半的不丢
    CHECK(b.type("a").handled);
    CHECK(b.key(kEsc).handled);
    CHECK(b.until([&] { const bool now = b.type("nihao").has("泥号"); b.key(kEsc); return now; }));
}

// 用户切换过的开关跨重启保留；方案里带初值的不受影响
void test_kept(const fs::path & shared, const fs::path & user) {
    auto opt = [](Box & b, const char * n) { bool on = false; CHECK(suzu_session_get_option(b.s, n, &on) == SUZU_OK); return on; };
    write_text(user / "user.yaml", "var:\n  option:\n    full_shape: true\n    emoji: false\n");
    {
        Box b(shared, user);
        CHECK(opt(b, "full_shape") && opt(b, "emoji") && !opt(b, "ascii_punct") && !opt(b, "traditionalization"));   // 旧引擎记下的接着用
        b.key('3', kCtrl | kShift);
        CHECK(opt(b, "ascii_punct"));
        const SuzuSnapshot * p = nullptr;
        CHECK(suzu_session_set_option(b.s, "traditionalization", true, &p) == SUZU_OK);
        suzu_snapshot_release(p);
        CHECK(suzu_session_set_option(b.s, "full_shape", false, &p) == SUZU_OK);
        suzu_snapshot_release(p);
        CHECK(suzu_session_set_option(b.s, "ascii_mode", true, &p) == SUZU_OK);   // 不在名单里
        suzu_snapshot_release(p);
    }
    Box b(shared, user);
    CHECK(opt(b, "ascii_punct") && opt(b, "traditionalization") && !opt(b, "full_shape") && !opt(b, "ascii_mode") && opt(b, "emoji"));
}

// 刚启动就来的按键不漏；词典读不了时由旧引擎接手，修好后换回来
void test_startup(const fs::path & shared, const fs::path & user) {
    {
        Box b(shared, user);
        CHECK(b.type("nihao").cands[0] == "你好");
    }
    const std::string sd = shared.u8string(), ud = user.u8string();
    auto first_key = [&](std::string * engine) {
        SuzuCoreConfig cfg;
        SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
        cfg.shared_data_dir = sd.c_str();
        cfg.user_data_dir = ud.c_str();
        cfg.app_name = "rime.suzu.test.hollow";
        SuzuCore * core = nullptr;
        SuzuSession * s = nullptr;
        const SuzuSnapshot * p = nullptr;
        suzu_core_create(&cfg, &core);
        suzu_session_create(core, &s);
        const SuzuStatus st = suzu_session_process_key(s, 'n', 0, &p);
        const Snap v = take(st, p);
        if (engine) { char * j = nullptr; suzu_core_diagnostics_json(core, &j); *engine = j; suzu_string_free(j); }
        suzu_session_destroy(s);
        suzu_core_destroy(core);
        return v;
    };
    CHECK(first_key(nullptr).raw == "n");
    const std::string dict = read_text(shared / "mini.dict.yaml");
    fs::remove(shared / "mini.dict.yaml");
    std::string diag;
    const Snap v = first_key(&diag);
    CHECK(v.handled && v.raw == "n" && v.token == 0);
    CHECK(diag.find("\"fallback\":true") != std::string::npos);
    write_text(shared / "mini.dict.yaml", dict);
    CHECK(first_key(nullptr).token != 0);
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) { std::fprintf(stderr, "用法：%s <临时目录>\n", argv[0]); return 2; }
    const fs::path root = fs::u8path(argv[1]);
    std::error_code ec;
    fs::remove_all(root, ec);
    use_engine("hollow");
    struct Case { const char * name; void (*run)(const fs::path &, const fs::path &); };
    for (const Case & c : {Case{"view", test_view}, {"learning", test_learning}, {"deleted", test_deleted}, {"import", test_import}, {"sync", test_sync}, {"redeploy", test_redeploy}, {"kept", test_kept}, {"startup", test_startup}}) {
        const int before = g_failures;
        write_shared(root / c.name / "shared");
        c.run(root / c.name / "shared", root / c.name / "user");
        std::printf("%s %s\n", g_failures == before ? "通过" : "失败", c.name);
    }
    if (!g_failures) fs::remove_all(root, ec);
    return g_failures ? 1 : 0;
}
