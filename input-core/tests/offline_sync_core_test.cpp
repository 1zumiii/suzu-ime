// 离线同步经 C 接口、用真的输入引擎走一遍（ime-303）：词频在内存里交换，sync_dir 指向别处时那里不留明文，
// 重启后不会凭空多出改动。只用临时目录。
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#include "suzu_core.h"
#include "sync/bundle.h"
#include "sync/folder_protocol.h"
#include "sync/space_code.h"

namespace fs = std::filesystem;
namespace sy = suzu::input::sync;

namespace {

int g_failures = 0;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::fprintf(stderr, "%s:%d: 检查失败：%s\n", __FILE__, __LINE__, #cond);  \
            ++g_failures;                                                              \
        }                                                                              \
    } while (0)

void write_text(const fs::path & p, const std::string & s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}

std::string read_text(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream o;
    o << in.rdbuf();
    return o.str();
}

void setup_shared(const fs::path & shared) {
    write_text(shared / "default.yaml", "config_version: '1.0'\nschema_list:\n  - schema: rime_ice\nmenu:\n  page_size: 5\n");
    write_text(shared / "rime_ice.dict.yaml", "---\nname: rime_ice\nversion: \"1.0\"\nsort: by_weight\n...\n行\txing\t300\n星\txing\t100\n和\the\t300\n河\the\t100\n");
    write_text(shared / "rime_ice.schema.yaml", R"(schema:
  schema_id: rime_ice
  name: "同步测试方案"
  version: "1.0"
switches:
  - name: ascii_mode
    reset: 0
menu:
  page_size: 5
engine:
  processors: [ascii_composer, speller, selector, navigator, express_editor]
  segmentors: [ascii_segmentor, abc_segmentor, fallback_segmentor]
  translators: [script_translator]
speller:
  alphabet: zyxwvutsrqponmlkjihgfedcba
translator:
  dictionary: rime_ice
  enable_user_dict: true
)");
}

struct Events {
    std::mutex mu;
    std::condition_variable cv;
    std::string step;
} g_ev;

void on_event(void *, const char * event, const char * detail) {
    if (std::string(event) != "offline_step") return;
    std::lock_guard<std::mutex> lk(g_ev.mu);
    g_ev.step = detail;
    g_ev.cv.notify_all();
}

struct App {
    SuzuCore * core = nullptr;
    SuzuSync * sync = nullptr;

    App(const fs::path & shared, const fs::path & user) {
        SuzuCoreConfig cfg;
        SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
        const std::string s = shared.u8string(), u = user.u8string(), l = (user / "logs").u8string();
        cfg.shared_data_dir = s.c_str();
        cfg.user_data_dir = u.c_str();
        cfg.log_dir = l.c_str();
        cfg.app_name = "rime.suzu.test.offline";
        cfg.distribution_name = "SuzuTest";
        cfg.distribution_code_name = "SuzuTest";
        cfg.distribution_version = "0.1.0";
        CHECK(suzu_core_create(&cfg, &core) == SUZU_OK);
        wait_idle();
        CHECK(suzu_sync_create(core, "测试机", "macos", on_event, nullptr, &sync) == SUZU_OK);
    }
    ~App() {
        suzu_sync_destroy(sync);
        suzu_core_destroy(core);
    }

    void wait_idle() {
        for (int i = 0; i < 3000 && (suzu_core_is_maintaining(core) || suzu_core_deploy_state(core) == SUZU_DEPLOY_RUNNING); i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    void type(const std::string & pinyin, const std::string & word) {
        SuzuSession * sess = nullptr;
        CHECK(suzu_session_create(core, &sess) == SUZU_OK);
        SuzuHostInfo host;
        SUZU_STRUCT_INIT(SuzuHostInfo, host);
        const SuzuSnapshot * snap = nullptr;
        suzu_session_activate(sess, &host, &snap);
        for (char ch : pinyin) {
            suzu_snapshot_release(snap);
            snap = nullptr;
            suzu_session_process_key(sess, ch, 0, &snap);
        }
        int index = -1;
        for (uint32_t i = 0; snap && i < snap->candidate_count; i++)
            if (snap->candidates[i].text && word == snap->candidates[i].text) index = static_cast<int>(i);
        CHECK(index >= 0);
        suzu_snapshot_release(snap);
        snap = nullptr;
        if (index >= 0) CHECK(suzu_session_command(sess, SUZU_CMD_SELECT, index, &snap) == SUZU_OK);
        suzu_snapshot_release(snap);
        suzu_session_destroy(sess);
    }

    std::string take(char * s) {
        const std::string v = s ? s : "";
        suzu_string_free(s);
        return v;
    }
    std::string status() {
        char * s = nullptr;
        CHECK(suzu_sync_offline_status_json(sync, &s) == SUZU_OK);
        return take(s);
    }
    // 没有远端，只让核心做一步
    sy::Step step(sy::Plan * plan) {
        char * s = nullptr;
        CHECK(suzu_sync_offline_begin(sync, R"({"task":"sync"})", &s) == SUZU_OK);
        CHECK(sy::from_json(take(s), plan));
        {
            std::lock_guard<std::mutex> lk(g_ev.mu);
            g_ev.step.clear();
        }
        CHECK(suzu_sync_offline_advance(sync, plan->run, "{}") == SUZU_OK);
        std::unique_lock<std::mutex> lk(g_ev.mu);
        CHECK(g_ev.cv.wait_for(lk, std::chrono::seconds(30), [] { return !g_ev.step.empty(); }));
        sy::Step v;
        CHECK(sy::from_json(g_ev.step, &v));
        CHECK(v.error.empty() && !v.busy);
        return v;
    }
};

// 传上去：把 out/ 里的放进 in/
void uploaded(const sy::Plan & plan) {
    const fs::path dir = fs::u8path(plan.dir);
    write_text(dir / "in" / plan.own, read_text(dir / "out" / plan.own));
}

int run(const fs::path & root) {
    const fs::path shared = root / "shared", user = root / "user 用户", elsewhere = root / "cloud drive";
    setup_shared(shared);
    // 用户把 Rime 的同步目录指到了网盘里
    write_text(user / "installation.yaml", "installation_id: \"test-machine\"\nsync_dir: \"" + elsewhere.u8string() + "\"\n");
    fs::create_directories(elsewhere);
    sy::Plan plan;
    sy::SpaceKey key;
    std::string code;
    {
        App app(shared, user);
        char * s = nullptr;
        CHECK(suzu_sync_offline_code(app.sync, &s) == SUZU_E_NOT_FOUND && s == nullptr);
        CHECK(suzu_sync_offline_begin(app.sync, R"({"task":"sync"})", &s) == SUZU_E_NOT_FOUND && s == nullptr);
        CHECK(suzu_sync_offline_join(app.sync, "K7M2Q") == SUZU_E_VALIDATION);
        CHECK(suzu_sync_offline_create(app.sync) == SUZU_OK && suzu_sync_offline_create(app.sync) == SUZU_E_INVALID_ARGUMENT);
        CHECK(suzu_sync_offline_code(app.sync, &s) == SUZU_OK);
        code = app.take(s);
        CHECK(code.size() == 29 && sy::derive_space(code, &key));
        CHECK(suzu_sync_offline_begin(app.sync, "not json", &s) == SUZU_E_VALIDATION);

        app.type("xing", "星");
        const sy::Step first = app.step(&plan);
        CHECK(first.upload == std::vector<std::string>{plan.own});
        std::string space, slot;
        CHECK(sy::parse_bundle_name(plan.own, &space, &slot) && space == key.id);
        sy::Bundle mine;
        CHECK(sy::open_bundle(key, slot, read_text(fs::u8path(plan.dir) / "out" / plan.own), &mine) == sy::Opened::Ok);
        CHECK(mine.name == "测试机" && mine.device.compare(0, 2, "sz") == 0);
        CHECK(mine.parts[sy::kWords].find("xing \t星\tc=1 ") != std::string::npos);
        uploaded(plan);
        CHECK(app.step(&plan).done());

        // 另一台设备的包：词频、小黑屋都并进来，本机的包不因此重写
        sy::Bundle other;
        other.device = "sz-other";
        other.name = "另一台";
        other.platform = "windows";
        other.seq = 1;
        other.marker = "m";
        other.parts[sy::kWords] = "# Rime user dictionary\n#@/db_name\tsuzu\n#@/db_type\tuserdb\n#@/tick\t40\nhe \t河\tc=7 d=3 t=40\n";
        other.parts[sy::kCold] = "1\t1700000000000\tdrop\t和\n";
        const std::string name = sy::bundle_name(key.id, "00112233445566aa"), before = read_text(fs::u8path(plan.dir) / "out" / plan.own);
        write_text(fs::u8path(plan.dir) / "in" / name, sy::seal_bundle(key, "00112233445566aa", other));
        CHECK(app.step(&plan).done());
        CHECK(read_text(fs::u8path(plan.dir) / "out" / plan.own) == before);
        CHECK(read_text(user / "suzu" / "cold_word_drop.tsv").find("drop\t和") != std::string::npos);
        CHECK(app.status().find("另一台") != std::string::npos && app.status().find("\"state\":\"ok\"") != std::string::npos);
        CHECK(app.status().find(code) == std::string::npos);

        // 网盘里的同步目录原样，什么都没写
        CHECK(fs::is_empty(elsewhere));
        CHECK(!fs::exists(user / "sync"));

        CHECK(suzu_sync_offline_invite(app.sync, "webdav", "https://dav.example.com/dav/", "alice", &s) == SUZU_OK);
        const std::string invite = app.take(s);
        CHECK(suzu_sync_offline_parse_invite(invite.c_str(), &s) == SUZU_OK);
        CHECK(app.take(s).find("\"code\":\"" + code + "\"") != std::string::npos);
        CHECK(suzu_sync_offline_parse_invite((" " + code + "\n").c_str(), &s) == SUZU_OK);   // 只给同步码
        CHECK(app.take(s) == R"({"service":"","address":"","account":"","code":")" + code + "\"}");
        std::string typo = code;
        typo[0] = typo[0] == 'A' ? 'B' : 'A';
        CHECK(suzu_sync_offline_parse_invite(typo.c_str(), &s) == SUZU_E_VALIDATION);
        CHECK(suzu_sync_offline_parse_invite("hello", &s) == SUZU_E_VALIDATION);
        CHECK(suzu_sync_offline_invite(app.sync, "webdav", "https://a:b@dav.example.com/", "alice", &s) == SUZU_E_VALIDATION);
    }
    {
        App app(shared, user);                   // 重启：词库重新读出来，内容没有变化
        CHECK(app.step(&plan).done());
        app.type("he", "河");                    // 并进来的词接着用
        CHECK(app.step(&plan).upload == std::vector<std::string>{plan.own});
        std::string slot;
        sy::Bundle mine;
        CHECK(sy::parse_bundle_name(plan.own, nullptr, &slot));
        CHECK(sy::open_bundle(key, slot, read_text(fs::u8path(plan.dir) / "out" / plan.own), &mine) == sy::Opened::Ok);
        CHECK(mine.parts[sy::kWords].find("he \t河\tc=8 ") != std::string::npos);
        CHECK(fs::is_empty(elsewhere));
        CHECK(suzu_sync_offline_set(app.sync, R"({"userdb":false})") == SUZU_OK);
        CHECK(suzu_sync_offline_leave(app.sync) == SUZU_OK);
        CHECK(app.status().find("\"joined\":false") != std::string::npos);
    }
    return g_failures ? 1 : 0;
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    const fs::path root = fs::u8path(argv[1]);
    std::error_code ec;
    fs::remove_all(root, ec);
    const int rc = run(root);
    std::printf(rc == 0 ? "offline_sync_core_test: OK\n" : "offline_sync_core_test: FAILED\n");
    return rc;
}
