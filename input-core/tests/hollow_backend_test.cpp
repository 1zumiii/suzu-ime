// 新引擎接在 suzu_core.h 后面的行为（ime-136）。只写参数给出的临时目录，不需要模型。
#include <algorithm>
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
fs::path g_fixtures;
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
  translators: [punct_translator, script_translator, suzu_native_translator@calc_translator]
speller: {alphabet: zyxwvutsrqponmlkjihgfedcba, delimiter: " '"}
punctuator:
  half_shape: {"/": "、", ",": "，"}
  full_shape: {"/": "、", ",": "，"}
translator: {dictionary: mini, enable_user_dict: true}
recognizer: {patterns: {calculator: "^cC.+"}}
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
    Box(const fs::path & shared, const fs::path & user, SuzuEventCallback on_event = nullptr) {
        const std::string sd = shared.u8string(), ud = user.u8string(), ld = (user / "logs").u8string();
        SuzuCoreConfig cfg;
        SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
        cfg.shared_data_dir = sd.c_str();
        cfg.user_data_dir = ud.c_str();
        cfg.log_dir = ld.c_str();
        cfg.app_name = "rime.suzu.test.hollow";
        cfg.event_callback = on_event;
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

constexpr int kCtrl = 1 << 2, kShift = 1 << 0, kLock = 1 << 1, kRelease = 1 << 30, kShiftL = 0xffe1, kCaps = 0xffe5;
constexpr int kEsc = 0xff1b, kBack = 0xff08, kReturn = 0xff0d, kSpace = 0x20;

void test_view(const fs::path & shared, const fs::path & user) {
    Box b(shared, user);
    CHECK(b.diag().find("\"input_engine\":\"hollow\"") != std::string::npos);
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
    // 计算器：前缀不显示，光标随之前移；回车仍上屏完整的编码
    v = b.type("cC1+2");
    CHECK(v.preedit == "1+2" && v.raw == "cC1+2" && v.caret == 3 && v.sel_end == 3 && !v.cands.empty() && v.cands[0] == "3");
    v = b.cmd(SUZU_CMD_SET_CARET, 1);
    CHECK(v.preedit == "cC1+2" && v.caret == 1);
    b.key(kEsc);
    // 单按 Shift 切的中英文跨输入框保持，不按应用自动切换
    CHECK(!b.activate("com.example.term").ascii);
    b.key(kShiftL);
    CHECK(b.key(kShiftL, kShift | kRelease).ascii);
    b.open("other.exe");
    CHECK(b.view().ascii);
    b.key(kShiftL);
    CHECK(!b.key(kShiftL, kShift | kRelease).ascii);
    // 开大写进的英文只算在当前输入框：换了输入框、在别处关大写，都不能停在英文
    CHECK(b.key(kCaps).ascii);
    b.open("other.exe");
    CHECK(!b.view().ascii);
    CHECK(!b.key('a', kLock).handled);
    CHECK(!b.key(kCaps, kLock).ascii);
    CHECK(b.type("ni").composing);
    b.key(kEsc);
    // 大写期间用 Shift 切回中文再切到英文，就是用户自己要的英文，照常保持
    b.key(kCaps);
    b.key(kShiftL, kLock);
    CHECK(!b.key(kShiftL, kShift | kLock | kRelease).ascii);
    b.key(kShiftL, kLock);
    CHECK(b.key(kShiftL, kShift | kLock | kRelease).ascii);
    b.open("other.exe");
    CHECK(b.view().ascii);
}

// 简繁用随包的那份词典：改了格式或文件名，这里就查不到
void test_traditional(const fs::path & shared, const fs::path & user) {
    write_shared(shared, "头发\ttou fa\t900\n");
    fs::copy(g_fixtures.parent_path().parent_path().parent_path() / "shared" / "opencc", shared / "opencc", fs::copy_options::recursive);
    write_text(shared / "mini.schema.yaml", read_text(shared / "mini.schema.yaml") +
               "traditionalize: {option_name: traditionalization, opencc_config: s2t.json}\n"
               "__patch:\n  engine/filters: [simplifier@traditionalize]\n");
    Box b(shared, user);
    CHECK(b.type("toufa").at("头发") == 0);
    b.key(kEsc);
    const SuzuSnapshot * p = nullptr;
    CHECK(suzu_session_set_option(b.s, "traditionalization", true, &p) == SUZU_OK);
    suzu_snapshot_release(p);
    CHECK(b.pick("toufa", "頭髮").commit == "頭髮");                // 整词，不是逐字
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


// 导入旧用户词库。样本由真正的 LevelDB 写出，不需要旧引擎
void test_legacy(const fs::path & shared, const fs::path & user) {
    fs::create_directories(user);
    fs::copy(g_fixtures / "mini.userdb", user / "mini.userdb");
    const fs::path words = user / "suzu" / "mini.words.tsv";
    {
        Box b(shared, user);
        CHECK(b.diag().find("\"imported\":2") != std::string::npos && b.diag().find("\"error\":\"\"") != std::string::npos);
        CHECK(b.type("gongshi").cands[0] == "攻势");
        b.key(kEsc);
        CHECK(b.deleted().find("拟好") != std::string::npos);
        CHECK(count_of(read_text(words), "攻势") == 3 && count_of(read_text(words), "拟好") == -1);
        b.pick("gongshi", "攻势");
    }
    for (const auto & e : fs::directory_iterator(g_fixtures / "mini.userdb"))                 // 一个字节都没动
        CHECK(read_text(user / "mini.userdb" / e.path().filename()) == read_text(e.path()));
    CHECK(std::distance(fs::directory_iterator(user / "mini.userdb"), fs::directory_iterator()) == 4);
    { Box b(shared, user); CHECK(b.diag().find("\"imported\":0") != std::string::npos); }
    CHECK(count_of(read_text(words), "攻势") == 4);                                            // 没变过的不重复导入
}


// 用着的时候才出现的旧词库（从别的输入法迁移过来）：重新载入就导入，不必重启
void test_legacy_late(const fs::path & shared, const fs::path & user) {
    Box b(shared, user);
    CHECK(b.type("gongshi").cands[0] == "公式");
    b.key(kEsc);
    fs::copy(g_fixtures / "mini.userdb", user / "staging");
    fs::rename(user / "staging", user / "mini.userdb");
    CHECK(suzu_core_deploy(b.core, false) == SUZU_OK);
    CHECK(b.until([&] { const bool now = b.type("gongshi").cands[0] == "攻势"; b.key(kEsc); std::this_thread::sleep_for(std::chrono::milliseconds(20)); return now; }));
}

// 旧词库有文件被占用：先用读得出的，之后读得到了再补全；期间不反复导入
void test_legacy_busy(const fs::path & shared, const fs::path & user) {
    fs::create_directories(user);
    fs::copy(g_fixtures / "mini.userdb", user / "mini.userdb");
    std::vector<fs::path> held;
    for (const auto & e : fs::directory_iterator(user / "mini.userdb")) if (e.path().filename().string().rfind("MANIFEST", 0) == 0) held.push_back(e.path());
    CHECK(held.size() == 1);
    write_text(user / "installation.yaml", "installation_id: me\n");                           // 旧引擎留下的快照：缺的从这里补
    write_text(user / "sync" / "me" / "mini.userdb.txt", "# Rime user dictionary\n#@/db_name\tmini\n#@/db_type\tuserdb\n#@/tick\t1\nni hao \t你号\tc=1 d=1 t=1\n");
    fs::permissions(held[0], fs::perms::none);
    if (std::ifstream(held[0])) { fs::permissions(held[0], fs::perms::owner_all); return; }     // Windows 与 root 下不生效
    { Box b(shared, user); CHECK(b.diag().find("\"error\":\"\"") == std::string::npos && b.until([&] { const bool found = b.type("nihao").has("你号"); b.key(kEsc); return found; })); }
    { Box b(shared, user); CHECK(b.diag().find("\"imported\":0") != std::string::npos); }
    fs::permissions(held[0], fs::perms::owner_all);
    { Box b(shared, user); CHECK(b.diag().find("\"imported\":2") != std::string::npos && b.diag().find("\"error\":\"\"") != std::string::npos); }
    { Box b(shared, user); CHECK(b.diag().find("\"imported\":0") != std::string::npos); }
}

// 旧词库没了、用户词坏了：从同步目录里本机自己的快照补回来，同步时也不拿空的去覆盖它
void test_own_snapshot(const fs::path & shared, const fs::path & user) {
    write_text(user / "installation.yaml", "installation_id: me\n");
    const fs::path own = user / "sync" / "me" / "mini.userdb.txt", words = user / "suzu" / "mini.words.tsv";
    write_text(own, "# Rime user dictionary\n#@/db_name\tmini\n#@/db_type\tuserdb\n#@/rime_version\t1.11.2\n#@/tick\t40\n#@/user_id\tme\n"
                    "ni hao \t拟好\tc=7 d=3 t=40\n");
    auto sync = [&](Box & b) {
        CHECK(b.until([&] { return suzu_core_sync_user_data(b.core) == SUZU_OK; }));
        CHECK(b.until([&] { return !suzu_core_is_maintaining(b.core); }));
    };
    {
        Box b(shared, user);
        CHECK(b.until([&] { return b.diag().find("\"imported\":1") != std::string::npos; }));    // 在后台补
        CHECK(b.type("nihao").cands[0] == "拟好");
        b.key(kEsc);
        b.pick("gongshi", "攻势");
        sync(b);
    }
    CHECK(read_text(own).find("拟好\tc=7 ") != std::string::npos && read_text(own).find("攻势\tc=1 ") != std::string::npos);
    { Box b(shared, user); CHECK(b.diag().find("\"imported\":0") != std::string::npos); }     // 没丢过就不再并入
    write_text(words, "");                                                                     // 断电后只剩空文件
    { Box b(shared, user); CHECK(b.until([&] { return b.diag().find("\"imported\":2") != std::string::npos; }) && b.type("gongshi").cands[0] == "攻势"); }
    const std::string kept = read_text(own);
    write_text(words, "# suzu-user-words 9\n");                                                // 用不了的文件：不同步，快照不动
    { Box b(shared, user); b.pick("nihao", "你好"); sync(b); }
    CHECK(read_text(own) == kept);
}

// 启动时同步目录没连上（网盘、移动硬盘），用户词又丢了：连上以后第一次同步要先补回来，不能拿不全的盖掉快照
void test_own_snapshot_offline(const fs::path & shared, const fs::path & user) {
    const fs::path disk = user.parent_path() / "disk", away = user.parent_path() / "disk-away";
    write_text(user / "installation.yaml", "installation_id: me\nsync_dir: \"" + disk.generic_u8string() + "\"\n");
    write_text(away / "me" / "mini.userdb.txt", "# Rime user dictionary\n#@/db_name\tmini\n#@/db_type\tuserdb\n#@/rime_version\t1.11.2\n#@/tick\t40\n#@/user_id\tme\n"
               "ni hao \t拟好\tc=7 d=3 t=40\n");
    Box b(shared, user);
    b.pick("gongshi", "攻势");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));                               // 后台那一次已经看过，没连上
    fs::rename(away, disk);
    CHECK(b.until([&] { return suzu_core_sync_user_data(b.core) == SUZU_OK; }));
    CHECK(b.until([&] { return !suzu_core_is_maintaining(b.core); }));
    const std::string kept = read_text(disk / "me" / "mini.userdb.txt");
    CHECK(kept.find("拟好\tc=7 ") != std::string::npos && kept.find("攻势\tc=1 ") != std::string::npos);
    CHECK(b.type("nihao").cands[0] == "拟好");
}

void test_sync(const fs::path & shared, const fs::path & user) {
    Box b(shared, user);
    b.pick("gongshi", "攻势");
    write_text(user / "sync" / "peer-1" / "mini.userdb.txt",
               "# Rime user dictionary\n#@/db_name\tmini\n#@/db_type\tuserdb\n#@/rime_version\t1.18.0\n#@/tick\t40\n#@/user_id\tpeer-1\n"
               "ni hao \t拟好\tc=7 d=3 t=40\ngong shi \t工事\tc=-2 d=0.1 t=12\n");
    CHECK(b.until([&] { return suzu_core_sync_user_data(b.core) == SUZU_OK; }));
    fs::path own;
    CHECK(b.until([&] {
        if (suzu_core_is_maintaining(b.core)) return false;
        for (const auto & d : fs::directory_iterator(user / "sync")) if (d.path().filename() != "peer-1" && fs::exists(d.path() / "mini.userdb.txt")) own = d.path() / "mini.userdb.txt";
        return !own.empty();
    }));
    const std::string mine = read_text(own);
    CHECK(mine.find("gong shi \t攻势\tc=1 ") != std::string::npos && mine.find("ni hao \t拟好\tc=7 ") != std::string::npos);
    for (int i = 0; i < 5; i++) {                // 同一份数据再同步几次，结果不变
        CHECK(b.until([&] { return suzu_core_sync_user_data(b.core) == SUZU_OK; }));
        CHECK(b.until([&] { return !suzu_core_is_maintaining(b.core); }));
        CHECK(read_text(own) == mine);
    }
    CHECK(mine.find("工事\tc=-2 ") != std::string::npos && mine.find("#@/db_type\tuserdb\n") != std::string::npos);
    CHECK(b.type("nihao").cands[0] == "拟好");
    b.key(kEsc);

    // 对方的快照没变就不再并入：打了些别的词以后，冷下来的热度不会被抬回去
    auto heat = [](const std::string & text) {
        const size_t at = text.find("ni hao \t拟好\t");
        return at == std::string::npos ? std::string() : text.substr(at, text.find('\n', at) - at);
    };
    auto sync = [&] {
        CHECK(b.until([&] { return suzu_core_sync_user_data(b.core) == SUZU_OK; }));
        CHECK(b.until([&] { return !suzu_core_is_maintaining(b.core); }));
        return read_text(own);
    };
    const std::string row = heat(mine);
    for (int i = 0; i < 20; i++) b.pick("gongshi", "攻势");
    CHECK(!row.empty() && heat(sync()) == row && heat(sync()) == row);
    const fs::path peer = user / "sync" / "peer-1" / "mini.userdb.txt";
    std::string next = read_text(peer);
    next.replace(next.find("c=7 d=3 t=40"), 12, "c=9 d=3 t=40");
    write_text(peer, next);                      // 对方又同步了一份新的：照常并入
    CHECK(sync().find("ni hao \t拟好\tc=9 ") != std::string::npos);
}

// 用户词被清空后，同步目录里已并入过的快照要重新并入
void test_sync_after_reset(const fs::path & shared, const fs::path & user) {
    write_text(user / "sync" / "peer-1" / "mini.userdb.txt",
               "# Rime user dictionary\n#@/db_name\tmini\n#@/db_type\tuserdb\n#@/rime_version\t1.18.0\n#@/tick\t40\n#@/user_id\tpeer-1\n"
               "ni hao \t拟好\tc=7 d=3 t=40\n");
    for (int i = 0; i < 2; i++) {
        {
            Box b(shared, user);
            CHECK(b.until([&] { return suzu_core_sync_user_data(b.core) == SUZU_OK; }));
            CHECK(b.until([&] { return !suzu_core_is_maintaining(b.core); }));
            CHECK(b.type("nihao").cands[0] == "拟好");
            b.key(kEsc);
        }
        CHECK(fs::remove(user / "suzu" / "mini.words.tsv"));
    }
}

int g_done = 0, g_bad = 0;
std::string g_detail;
void on_event(void *, SuzuEventType type, SuzuSession *, const char * detail) {
    if (type == SUZU_EVENT_DEPLOY_SUCCEEDED) g_done++;
    if (type == SUZU_EVENT_DEPLOY_FAILED) { g_bad++; g_detail = detail ? detail : ""; }
}

// 改了词典、补丁、设置，不必部署，停下来再打字就用上；组字中不换；写坏的配置不换上
void test_update(const fs::path & shared, const fs::path & user) {
    g_done = g_bad = 0;
    Box b(shared, user, on_event);
    auto soon = [&](auto && ok) {                                  // 模拟用户隔一会儿打一个词
        return b.until([&] { const bool now = ok(b.type("nihao")); b.key(kEsc); std::this_thread::sleep_for(std::chrono::milliseconds(20)); return now; });
    };
    CHECK(!b.type("nihao").has("泥号"));
    write_shared(shared, "泥号\tni hao\t5000\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    CHECK(b.key('a').composing && !b.view().has("泥号"));            // 打到一半的不受影响
    b.key(kEsc);
    CHECK(soon([](const Snap & v) { return v.has("泥号"); }));
    CHECK(g_done == 1 && g_bad == 0);

    // 输入框里切换过的开关不因为换引擎变回去
    const SuzuSnapshot * p = nullptr;
    suzu_session_set_option(b.s, "emoji", false, &p);
    suzu_snapshot_release(p);
    write_text(user / "mini.custom.yaml", "patch:\n  menu/page_size: 2\n");
    CHECK(soon([](const Snap & v) { return v.cands.size() == 2; }));
    bool on = true;
    CHECK(suzu_session_get_option(b.s, "emoji", &on) == SUZU_OK && !on);
    char * j = nullptr;
    CHECK(suzu_core_config_get_json(b.core, "mini.schema", "menu", &j) == SUZU_OK && std::string(j) == "{\"page_size\":2}");
    suzu_string_free(j);
    CHECK(suzu_core_schema_list_json(b.core, &j) == SUZU_OK && std::string(j) == "[{\"id\":\"mini\",\"name\":\"小方案\"}]");
    suzu_string_free(j);
    CHECK(read_text(user / "build" / "mini.schema.yaml").find("page_size: 2\n") != std::string::npos);

    // 写坏了：接着用原来的，说清是哪个文件哪一行；改好就用上
    write_text(user / "mini.custom.yaml", "patch:\n  menu/page_size: 3\n   x: [\n");
    CHECK(b.until([&] { b.type("nihao"); b.key(kEsc); return g_bad > 0; }));
    CHECK(g_bad == 1 && g_detail.rfind("mini.custom.yaml 第 3 行", 0) == 0);
    CHECK(b.type("nihao").cands.size() == 2);
    b.key(kEsc);
    write_text(user / "mini.custom.yaml", "patch:\n  menu/page_size: 3\n");
    // 设置页保存后会通知，不必等按键
    CHECK(suzu_core_reload_settings(b.core) == SUZU_OK);
    CHECK(b.until([&] { return g_done == 3; }));
    CHECK(b.type("nihao").cands.size() == 3);
    b.key(kEsc);
    // 另一个文件写坏了：挡一次并说明，之后改别的照常生效；再存一次还是坏的，再挡
    const int bad = g_bad, done = g_done;
    write_text(user / "default.custom.yaml", "patch: [\n");
    CHECK(suzu_core_reload_settings(b.core) == SUZU_OK);
    CHECK(b.until([&] { return g_bad == bad + 1; }) && g_detail.rfind("default.custom.yaml", 0) == 0);
    write_text(user / "mini.custom.yaml", "patch:\n  menu/page_size: 2\n");
    CHECK(suzu_core_reload_settings(b.core) == SUZU_OK);
    CHECK(b.until([&] { return g_done == done + 1; }) && g_bad == bad + 1);
    CHECK(b.type("nihao").cands.size() == 2);
    b.key(kEsc);
    fs::remove(user / "default.custom.yaml");
    write_text(user / "mini.custom.yaml", "patch:\n  menu/page_size: 3\n");
    CHECK(suzu_core_reload_settings(b.core) == SUZU_OK);
    CHECK(b.until([&] { return g_done == done + 2; }));
    CHECK(b.type("nihao").cands.size() == 3);
    b.key(kEsc);
    // 什么都没变时连点“重新载入”：每次都有回音，但不换引擎
    auto swaps = [&] {
        char * d = nullptr;
        suzu_core_diagnostics_json(b.core, &d);
        const std::string t = d ? d : "";
        suzu_string_free(d);
        const size_t i = t.find("\"swaps\":");
        return i == std::string::npos ? -1 : std::atoi(t.c_str() + i + 8);
    };
    const int before = swaps();
    for (int i = 0; i < 20; i++) CHECK(suzu_core_deploy(b.core, i % 2) == SUZU_OK);
    CHECK(b.until([&] { return g_done >= done + 3; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(before > 0 && swaps() == before);
    CHECK(suzu_core_rebuild_index(nullptr) == SUZU_E_INVALID_ARGUMENT);
    CHECK(suzu_core_rebuild_index(b.core) == SUZU_OK);
    CHECK(b.until([&] { return swaps() == before + 1; }));
    CHECK(fs::is_regular_file(user / "suzu/index/generation"));
    // 连改几次，停在最后一次的值上，不必等下一次按键
    for (int i = 1; i <= 10; i++) {
        write_text(user / "mini.custom.yaml", "patch:\n  menu/page_size: " + std::to_string(i % 2 ? 2 : 3) + "\n  x/n: " + std::to_string(i) + "\n");
        CHECK(suzu_core_reload_settings(b.core) == SUZU_OK);
    }
    CHECK(b.until([&] { return suzu_core_config_get_json(b.core, "mini.schema", "x/n", &j) == SUZU_OK && [&] { const std::string v = j; suzu_string_free(j); return v == "10"; }(); }));
    CHECK(!fs::exists(user / "build" / "mini.table.bin"));                                    // 全程没有让 librime 编译
}

// 用户导入的词库：装上、查得到样例词才算数，停用后撤下，都不必部署
void test_packs(const fs::path & shared, const fs::path & user) {
    auto renamed = [&](const char * from, const char * to, const std::string & extra) {   // 导入词库挂在主方案 rime_ice 上
        std::string t = read_text(shared / from);
        for (size_t i = 0; (i = t.find("mini", i)) != std::string::npos;) t.replace(i, 4, "rime_ice");
        fs::remove(shared / from);
        write_text(shared / to, t + extra);
    };
    renamed("default.yaml", "default.yaml", "");
    renamed("mini.schema.yaml", "rime_ice.schema.yaml", "__patch: [suzu_dicts:/patch?]\n");
    renamed("mini.dict.yaml", "rime_ice.dict.yaml", "");
    g_done = g_bad = 0;
    Box b(shared, user, on_event);
    CHECK(!b.type("gongshihao").has("公是好"));
    b.key(kEsc);
    write_text(user / "my.txt", "公是好\tgong shi hao\n你是公\tni shi gong\n");
    const std::string ud = user.u8string(), sd = shared.u8string(), file = (user / "my.txt").u8string();
    auto call = [&](auto && f) { char * j = nullptr; CHECK(f(&j) == SUZU_OK); std::string r = j ? j : ""; suzu_string_free(j); return r; };
    auto field = [](const std::string & j, const std::string & k) {
        const size_t i = j.find("\"" + k + "\":\"");
        return i == std::string::npos ? std::string() : j.substr(i + k.size() + 4, j.find('"', i + k.size() + 4) - i - k.size() - 4);
    };
    const std::string token = field(call([&](char ** j) { return suzu_dicts_preview_json(ud.c_str(), sd.c_str(), file.c_str(), j); }), "token");
    call([&](char ** j) { return suzu_dicts_commit_json(ud.c_str(), sd.c_str(), token.c_str(), "{\"name\":\"我的\",\"mode\":\"supplement\"}", j); });
    auto has = [&](bool want) {
        return b.until([&] { const bool now = b.type("gongshihao").has("公是好"); b.key(kEsc); std::this_thread::sleep_for(std::chrono::milliseconds(20)); return now == want; });
    };
    CHECK(has(true));
    CHECK(b.until([&] { return !fs::exists(user / "suzu_dicts" / "pending.txt"); }) && fs::exists(user / "suzu_dicts" / "active.txt"));
    const std::string id = field(call([&](char ** j) { return suzu_dicts_list_json(ud.c_str(), j); }), "id");
    call([&](char ** j) { return suzu_dicts_update_json(ud.c_str(), sd.c_str(), id.c_str(), "{\"enabled\":false}", j); });
    CHECK(has(false));
    CHECK(g_bad == 0);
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

// 刚启动就来的按键不漏；用户目录里的方案坏了用内置的，内置的也坏了就放行按键；修好后都会自己恢复
void test_startup(const fs::path & shared, const fs::path & user) {
    const std::string sd = shared.u8string(), ud = user.u8string();
    {
        SuzuCoreConfig cfg;
        SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
        cfg.shared_data_dir = sd.c_str();
        cfg.user_data_dir = ud.c_str();
        cfg.app_name = "rime.suzu.test.hollow";
        cfg.distribution_code_name = "Suzu";
        cfg.distribution_version = "1";
        SuzuCore * core = nullptr;
        SuzuSession * s = nullptr;
        const SuzuSnapshot * p = nullptr;
        suzu_core_create(&cfg, &core);
        suzu_session_create(core, &s);
        const SuzuStatus st = suzu_session_process_key(s, 'n', 0, &p);
        const Snap v = take(st, p);
        CHECK(v.raw == "n" && v.token != 0);
        suzu_session_destroy(s);
        suzu_core_destroy(core);
    }
    CHECK(read_text(user / "installation.yaml").find("installation_id: ") != std::string::npos);

    const std::string page2 = "patch:\n  menu/page_size: 2\n";
    auto resumes = [&](Box & b, size_t page) {
        return b.until([&] { const Snap v = b.type("nihao"); b.key(kEsc); std::this_thread::sleep_for(std::chrono::milliseconds(20)); return v.cands.size() == page; });
    };
    for (const char * bad : {"default.yaml", "mini.schema.yaml", "mini.dict.yaml"}) {   // 用户目录里放了一份坏的
        g_done = g_bad = 0;
        write_text(user / "mini.custom.yaml", page2);
        write_text(user / bad, std::string(bad) == "mini.dict.yaml" ? "---\nname: mini\n...\n" : "schema: [\n");
        Box b(shared, user, on_event);
        Snap v = b.type("nihao");
        CHECK(v.cands.size() == 2 && v.cands[0] == "你好");              // 设置与补丁仍然有效
        b.key(kEsc);
        CHECK(b.diag().find("\"fallback\":true") != std::string::npos && suzu_core_deploy_state(b.core) == SUZU_DEPLOY_FAILED);
        CHECK(b.until([&] { return g_bad == 1; }) && !g_detail.empty() && g_done == 0);
        write_text(user / "mini.custom.yaml", "patch:\n  menu/page_size: 3\n");      // 这时改设置也生效
        CHECK(resumes(b, 3));
        CHECK(b.diag().find("\"fallback\":true") != std::string::npos);
        fs::remove(user / bad);
        CHECK(b.until([&] { b.type("nihao"); b.key(kEsc); return b.diag().find("\"fallback\":false") != std::string::npos; }));
        CHECK(suzu_core_deploy_state(b.core) == SUZU_DEPLOY_IDLE && b.until([&] { return g_done == 1; }));
    }

    const std::string dict = read_text(shared / "mini.dict.yaml");
    fs::remove(shared / "mini.dict.yaml");
    g_bad = 0;
    Box b(shared, user, on_event);
    const auto from = std::chrono::steady_clock::now();
    for (char c : std::string("nihao")) CHECK(!b.key(c).handled);        // 交给应用，不吞也不卡
    CHECK(std::chrono::steady_clock::now() - from < std::chrono::seconds(1));
    CHECK(b.diag().find("\"loading\":false") != std::string::npos && suzu_core_deploy_state(b.core) == SUZU_DEPLOY_FAILED && b.until([&] { return g_bad >= 1; }));
    char * j = nullptr;
    CHECK(suzu_core_deleted_word_restore_json(b.core, "mini", "ni hao", "你好", &j) == SUZU_E_NOT_READY);
    suzu_string_free(j);
    CHECK(suzu_core_sync_user_data(b.core) == SUZU_E_NOT_READY);
    write_text(shared / "mini.dict.yaml", dict);
    CHECK(resumes(b, 3));
}

}  // namespace

// 安装前预建：词库还在暂存目录，建好的索引在换到正式目录后直接用，不再重建
void test_prebuild(const fs::path & shared, const fs::path & user) {
    const fs::path staged = shared.parent_path() / "staged";
    fs::rename(shared, staged);
    CHECK(suzu_prebuild_index(user.u8string().c_str(), staged.u8string().c_str(), shared.u8string().c_str()) == SUZU_OK);
    const auto list = [&] {
        std::vector<std::pair<std::string, fs::file_time_type>> v;
        std::error_code ec;
        for (const auto & e : fs::directory_iterator(user / "suzu" / "index", ec)) v.push_back({e.path().filename().u8string(), e.last_write_time()});
        std::sort(v.begin(), v.end());
        return v;
    };
    const auto before = list();
    CHECK(!before.empty());
    fs::rename(staged, shared);
    {
        Box c(shared, user);
        CHECK(c.type("nihao").has("你好"));
    }
    CHECK(list() == before);
}

// 在设置里选码表方案：列得出来，写进设置后不重启就换上，再换回拼音
void test_code_scheme(const fs::path & shared, const fs::path & user) {
    write_text(shared / "mini.schema.yaml", read_text(shared / "mini.schema.yaml") + "__patch:\n  - suzu_settings:/patch?\n");
    write_text(shared / "tables" / "duo.schema.yaml", "schema: {name: 两码}\nspeller: {max_code_length: 2, auto_select: true, auto_clear: max_length}\ntranslator: {dictionary: duo}\nreverse_lookup: {prefix: z}\n"
               "engine: {translators: [table_translator, reverse_lookup_translator]}\n");
    write_text(shared / "tables" / "duo.dict.yaml", "---\nname: duo\nencoder:\n  rules:\n    - {length_equal: 2, formula: AaBb}\n...\n你\tni\t9\n尼\tni\t3\n好\tha\t9\n");
    fs::create_directories(user);
    char * j = nullptr;
    CHECK(suzu_settings_describe_all_json(user.u8string().c_str(), shared.u8string().c_str(), &j) == SUZU_OK);
    const std::string d = j ? j : "";
    suzu_string_free(j);
    CHECK(d.find(R"("options":["不用形码","两码"],"values":["","duo"],"option_help":["按字形编码打字。","按字形编码打字。忘了怎么打，按 z 再打拼音。"])") != std::string::npos && d.find("suzu_table/mixed_pinyin") != std::string::npos);
    CHECK(d.find(R"("label":"输入方式")") != std::string::npos);   // 全拼、双拼、形码在同一张卡片里选

    const auto use = [&](Box & b, const char * json) {
        CHECK(suzu_settings_write_json(user.u8string().c_str(), json, nullptr) == SUZU_OK);
        suzu_core_reload_settings(b.core);
    };
    const auto pinyin = [](Box & b) { b.cmd(SUZU_CMD_CLEAR_COMPOSITION); return b.type("nihao").has("你好"); };
    {
        Box b(shared, user);
        CHECK(pinyin(b));
        b.cmd(SUZU_CMD_CLEAR_COMPOSITION);
        use(b, R"({"suzu_table/scheme":"duo"})");
        CHECK(b.until([&] { b.cmd(SUZU_CMD_CLEAR_COMPOSITION); return b.type("ni").has("尼"); }));
        CHECK(b.view().schema == "两码" && b.key(' ').commit == "你" && b.type("ha").commit == "好");
        CHECK(b.type("znihao").has("你好") && b.key(' ').commit == "你好");
        CHECK(b.type("nx").cands == std::vector<std::string>{"按 z 用拼音查"} && b.key('1').commit.find("拼音") == std::string::npos);   // 打空时的提示只是看的，选不中
        b.cmd(SUZU_CMD_CLEAR_COMPOSITION);
        CHECK(suzu_settings_write_json(user.u8string().c_str(), R"({"suzu_table/scheme":"../x"})", nullptr) == SUZU_E_VALIDATION);
        for (const char * k : {"ni", "ni"}) { b.type(k); const Snap s = b.key('2'); CHECK(s.commit == "尼"); suzu_session_commit_result(b.s, s.commit_id, true); }   // 尼尼 → ni：第一个字的首码加第二个字的第二码
        use(b, R"({"suzu_table/scheme":""})");
        CHECK(b.until([&] { return pinyin(b); }) && b.view().schema == "小方案");
        b.cmd(SUZU_CMD_CLEAR_COMPOSITION);
    }
    {
        CHECK(suzu_settings_write_json(user.u8string().c_str(), R"({"suzu_table/scheme":"duo"})", nullptr) == SUZU_OK);
        Box b(shared, user);                      // 造的词重启后还在
        CHECK(b.type("ni").has("尼尼") && b.view().cands.back() == "尼尼");
    }
    CHECK(suzu_settings_write_json(user.u8string().c_str(), R"({"suzu_table/scheme":"没有"})", nullptr) == SUZU_OK);
    Box b(shared, user);                          // 选的方案不见了：照常打拼音
    CHECK(pinyin(b));
}

int main(int argc, char ** argv) {
    if (argc < 3) { std::fprintf(stderr, "用法：%s <临时目录> <样本目录>\n", argv[0]); return 2; }
    const fs::path root = fs::u8path(argv[1]);
    g_fixtures = fs::u8path(argv[2]);
    std::error_code ec;
    fs::remove_all(root, ec);
    struct Case { const char * name; void (*run)(const fs::path &, const fs::path &); };
    const std::vector<Case> cases = {
        {"view", test_view}, {"traditional", test_traditional}, {"learning", test_learning}, {"deleted", test_deleted}, {"legacy", test_legacy}, {"legacy_late", test_legacy_late}, {"legacy_busy", test_legacy_busy},
        {"own_snapshot", test_own_snapshot}, {"own_snapshot_offline", test_own_snapshot_offline}, {"sync", test_sync}, {"sync_reset", test_sync_after_reset},
        {"update", test_update}, {"packs", test_packs}, {"kept", test_kept}, {"startup", test_startup}, {"prebuild", test_prebuild}, {"code_scheme", test_code_scheme},
    };
    for (const Case & c : cases) {
        const int before = g_failures;
        write_shared(root / c.name / "shared");
        c.run(root / c.name / "shared", root / c.name / "user");
        std::printf("%s %s\n", g_failures == before ? "通过" : "失败", c.name);
    }
    if (!g_failures) fs::remove_all(root, ec);
    return g_failures ? 1 : 0;
}
