// 无窗口集成测试：两台“设备”（两个进程，各自一个 Rime 与用户目录）配对并同步（ime-201），蓝牙用一对本机套接字代替。
// 覆盖：真实的 Rime 同步（维护线程异步进行，要等它结束）、对方的词频合并进本机词典、配置单向整份覆盖。
// 两台设备各占一个进程，所以 fork 出 B；只在 POSIX 上跑。
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#include "suzu_core.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
const char * g_role = "A";
std::atomic<int> sync_ok{0}, sync_failed{0}, deploy_failed{0};

#define CHECK(cond)                                                                        \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::fprintf(stderr, "[%s] %s:%d: 检查失败：%s\n", g_role, __FILE__, __LINE__, #cond); \
            ++g_failures;                                                                  \
        }                                                                                  \
    } while (0)

void write_text(const fs::path & p, const std::string & content) {
    fs::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary);
    ofs << content;
}

std::string read_text(const fs::path & p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

// 主词典按桌面端的名字叫 rime_ice（同步按主词典名收发快照）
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
  translators: [script_translator, suzu_native_translator@ab_question_translator]
speller:
  alphabet: zyxwvutsrqponmlkjihgfedcba
translator:
  dictionary: rime_ice
  enable_user_dict: true
)");
}

void wait_idle(SuzuCore * core) {
    for (int i = 0; i < 3000; ++i) {
        if (!suzu_core_is_maintaining(core) && suzu_core_deploy_state(core) != SUZU_DEPLOY_RUNNING) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

SuzuCore * create_core(const fs::path & shared, const fs::path & user) {
    SuzuCoreConfig cfg;
    SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
    const std::string s = shared.u8string(), u = user.u8string(), l = (user / "logs").u8string();
    cfg.shared_data_dir = s.c_str();
    cfg.user_data_dir = u.c_str();
    cfg.log_dir = l.c_str();
    cfg.app_name = "rime.suzu.test.sync";
    cfg.distribution_name = "SuzuTest";
    cfg.distribution_code_name = "SuzuTest";
    cfg.distribution_version = "0.1.0";
    cfg.event_callback = [](void *, SuzuEventType type, SuzuSession *, const char *) {
        if (type == SUZU_EVENT_SYNC_SUCCEEDED) ++sync_ok;
        if (type == SUZU_EVENT_SYNC_FAILED) ++sync_failed;
        if (type == SUZU_EVENT_DEPLOY_FAILED) ++deploy_failed;
    };
    SuzuCore * core = nullptr;
    CHECK(suzu_core_create(&cfg, &core) == SUZU_OK);
    if (core) wait_idle(core);
    return core;
}

// 事件：配对码到了就确认；同步结果计数
struct Events {
    std::mutex mu;
    std::condition_variable cv;
    int synced_ok = 0, synced_fail = 0, paired = 0, failed = 0, links = 0;
    std::string last_synced, linked;
    SuzuSync * sync = nullptr;
};
Events g_ev;

std::string field(const std::string & json, const std::string & key) {
    const std::string k = "\"" + key + "\":";
    auto p = json.find(k);
    if (p == std::string::npos) return {};
    p += k.size();
    if (json[p] == '"') {
        auto e = json.find('"', p + 1);
        return json.substr(p + 1, e - p - 1);
    }
    auto e = json.find_first_of(",}", p);
    return json.substr(p, e - p);
}

void on_event(void *, const char * event, const char * detail) {
    const std::string e = event, d = detail;
    if (e == "pair_code") {
        suzu_sync_confirm(g_ev.sync, field(d, "peer").c_str(), true);
        return;
    }
    std::lock_guard<std::mutex> lk(g_ev.mu);
    if (e == "paired") g_ev.paired++;
    else if (e == "link") {
        if (field(d, "up") == "true") {
            g_ev.links++;
            g_ev.linked = field(d, "peer");
        }
    }
    else if (e == "pair_failed") {
        g_ev.failed++;
        std::fprintf(stderr, "[%s] pair_failed %s\n", g_role, d.c_str());
    } else if (e == "synced") {
        if (field(d, "ok") == "true") g_ev.synced_ok++;
        else {
            g_ev.synced_fail++;
            std::fprintf(stderr, "[%s] synced %s\n", g_role, d.c_str());
        }
        g_ev.last_synced = d;
    }
    g_ev.cv.notify_all();
}

bool wait_synced(int successes, int failures = 0) {
    std::unique_lock<std::mutex> lk(g_ev.mu);
    return g_ev.cv.wait_for(lk, std::chrono::seconds(120), [&] {
        return g_ev.synced_ok + g_ev.synced_fail >= successes + failures || g_ev.failed > 0;
    }) && g_ev.synced_ok == successes && g_ev.synced_fail == failures;
}

bool wait_links(int n) {
    std::unique_lock<std::mutex> lk(g_ev.mu);
    return g_ev.cv.wait_for(lk, std::chrono::seconds(60), [&] { return g_ev.links >= n; });
}

// 代替蓝牙：每个包前加 2 字节长度，走一对套接字。同步失败后连接会断开，所以备了几对，断一条就接下一条
constexpr int kRadios = 3;
int g_radio[kRadios][2];

class Radio {
public:
    explicit Radio(bool central) : central_(central), th_([this] { run(); }) {}
    ~Radio() { th_.join(); }
    // 断了不再接下一条。先调它，再 suzu_sync_destroy（会断开现有的），最后析构
    void last() { quit_ = true; }

private:
    static bool all(int fd, uint8_t * p, size_t n, bool out) {
        while (n > 0) {
            const ssize_t r = out ? ::write(fd, p, n) : ::read(fd, p, n);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) return false;
            p += r;
            n -= static_cast<size_t>(r);
        }
        return true;
    }
    static int32_t send(void * user, const uint8_t * data, int32_t size) {
        uint8_t b[600];
        b[0] = static_cast<uint8_t>(size >> 8);
        b[1] = static_cast<uint8_t>(size & 0xff);
        std::copy(data, data + size, b + 2);
        return all(static_cast<Radio *>(user)->fd_, b, static_cast<size_t>(size) + 2, true) ? 1 : -1;
    }
    static void closed(void * user, int32_t) {
        auto * me = static_cast<Radio *>(user);
        me->closed_ = true;
        ::shutdown(me->fd_, SHUT_RDWR);   // 让读的那边醒来；对方仍能读完已发出的包
    }
    void run() {
        for (int i = 0; i < kRadios && !quit_; i++) {
            fd_ = g_radio[i][central_ ? 0 : 1];
            closed_ = false;
            SuzuSyncLink * link = nullptr;
            if (suzu_sync_link_open(g_ev.sync, central_, 244, send, closed, this, &link) != SUZU_OK) return;
            suzu_sync_link_start(link);
            uint8_t head[2], body[600];
            while (all(fd_, head, 2, false)) {
                const size_t n = (size_t(head[0]) << 8) | head[1];
                if (n > sizeof body || !all(fd_, body, n, false)) break;
                suzu_sync_link_packet(link, body, static_cast<int32_t>(n));
            }
            suzu_sync_link_close(link, true);
            while (!closed_) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            suzu_sync_link_free(link);
        }
    }
    const bool central_;
    int fd_ = -1;
    std::atomic<bool> closed_{false}, quit_{false};
    std::thread th_;
};

std::string installation_id(const fs::path & user) {
    const std::string t = read_text(user / "installation.yaml");
    auto p = t.find("installation_id:");
    if (p == std::string::npos) return {};
    p = t.find_first_not_of(" \t\"", p + 16);
    auto e = t.find_first_of("\"\r\n", p);
    return t.substr(p, e - p);
}

SuzuSession * type_and_pick(SuzuCore * core, const std::string & pinyin, const std::string & word) {
    SuzuSession * sess = nullptr;
    CHECK(suzu_session_create(core, &sess) == SUZU_OK);
    if (!sess) return nullptr;
    SuzuHostInfo host;
    SUZU_STRUCT_INIT(SuzuHostInfo, host);
    const SuzuSnapshot * snap = nullptr;
    suzu_session_activate(sess, &host, &snap);
    suzu_snapshot_release(snap);
    snap = nullptr;
    for (char ch : pinyin) {
        if (snap) suzu_snapshot_release(snap);
        snap = nullptr;
        suzu_session_process_key(sess, ch, 0, &snap);
    }
    int idx = -1;
    for (uint32_t i = 0; snap && i < snap->candidate_count; ++i)
        if (snap->candidates[i].text && word == snap->candidates[i].text) idx = static_cast<int>(i);
    CHECK(idx >= 0);
    suzu_snapshot_release(snap);
    const SuzuSnapshot * sel = nullptr;
    if (idx >= 0) CHECK(suzu_session_command(sess, SUZU_CMD_SELECT, idx, &sel) == SUZU_OK);
    if (sel) suzu_snapshot_release(sel);
    return sess;
}

// 正反问句会经原生候选管线再查一次 script_translator，输入结束后会话仍然存活。
void query_translation(SuzuSession * sess) {
    const SuzuSnapshot * snap = nullptr;
    for (char ch : std::string("xingbuxinghe")) {
        CHECK(suzu_session_process_key(sess, ch, 0, &snap) == SUZU_OK);
        suzu_snapshot_release(snap);
        snap = nullptr;
    }
    CHECK(suzu_session_command(sess, SUZU_CMD_CLEAR_COMPOSITION, 0, &snap) == SUZU_OK);
    suzu_snapshot_release(snap);
}

// B：等 A 来连，核对双方同步结果、词典和设置
int run_b(const fs::path & root) {
    g_role = "B";
    const fs::path user = root / "b";
    SuzuCore * core = create_core(root / "shared", user);
    if (!core) return 1;
    {
        // 输入法用过一次就有了本机词典（Rime 只合并本机已有的词典）；B 激活过但没打过字
        SuzuSession * sess = nullptr;
        CHECK(suzu_session_create(core, &sess) == SUZU_OK);
        SuzuHostInfo host;
        SUZU_STRUCT_INIT(SuzuHostInfo, host);
        const SuzuSnapshot * snap = nullptr;
        if (sess) suzu_session_activate(sess, &host, &snap);
        suzu_snapshot_release(snap);
        suzu_session_destroy(sess);
    }
    CHECK(suzu_sync_create(core, "Device B", "macos", on_event, nullptr, &g_ev.sync) == SUZU_OK);
    {
        Radio radio(false);
        CHECK(wait_synced(2, 1));
        radio.last();
        suzu_sync_destroy(g_ev.sync);
    }

    // 再同步一次，让 Rime 导出合并后的本机快照
    CHECK(suzu_core_sync_user_data(core) == SUZU_OK);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    wait_idle(core);
    const std::string mine = read_text(user / "sync" / installation_id(user) / "rime_ice.userdb.txt");
    CHECK(mine.find("\t星\t") != std::string::npos);

    char * values = nullptr;
    const std::string u = user.u8string();
    CHECK(suzu_settings_read_json(u.c_str(), &values) == SUZU_OK);
    CHECK(values && std::string(values).find("\"suzu_personal/recent\":false") != std::string::npos);
    suzu_string_free(values);
    suzu_core_destroy(core);
    CHECK(sync_ok == 1 && sync_failed == 0 && deploy_failed == 0);
    return g_failures == 0 ? 0 : 1;
}

int run_a(const fs::path & root, pid_t child) {
    const fs::path user = root / "a";
    SuzuCore * core = create_core(root / "shared", user);
    if (!core) return 1;
    auto * live = type_and_pick(core, "xing", "星");   // A 打过“星”，B 没打过
    query_translation(live);

    CHECK(suzu_sync_create(core, "Device A", "macos", on_event, nullptr, &g_ev.sync) == SUZU_OK);
    auto radio = std::make_unique<Radio>(true);
    CHECK(wait_links(1));
    const std::string peer = [] {
        std::lock_guard<std::mutex> lk(g_ev.mu);
        return g_ev.linked;
    }();
    CHECK(!peer.empty());
    // A 改一项设置，配对时选本机做主机：配对后不自动同步，显式触发首次同步
    const std::string u = user.u8string();
    char * errs = nullptr;
    CHECK(suzu_settings_write_json(u.c_str(), R"({"suzu_personal/recent":false})", &errs) == SUZU_OK);
    suzu_string_free(errs);
    CHECK(suzu_sync_pair_linked(g_ev.sync, peer.c_str(), true) == SUZU_OK);
    {
        std::unique_lock<std::mutex> lk(g_ev.mu);
        CHECK(g_ev.cv.wait_for(lk, std::chrono::seconds(30), [] { return g_ev.paired >= 1 || g_ev.failed > 0; }));
    }
    CHECK(g_ev.paired == 1);
    CHECK(g_ev.synced_ok == 0);

    char * peers = nullptr;
    CHECK(suzu_sync_peers_json(g_ev.sync, &peers) == SUZU_OK);
    CHECK(peers && field(peers, "id") == peer);
    suzu_string_free(peers);
    CHECK(suzu_sync_now(g_ev.sync, peer.c_str(), "", 0) == SUZU_OK);
    CHECK(wait_synced(1));
    CHECK(field(g_ev.last_synced, "userdb_sent") == "true");
    CHECK(field(g_ev.last_synced, "config_sent") == "true");
    query_translation(live);

    // 已有可读的旧快照，但本次后台合并失败。不能发送旧快照，也不能向任一端报成功。
    const auto broken = user / "sync" / "broken" / "rime_ice.userdb.txt";
    write_text(broken, "#@/db_name\trime_ice\n#@/db_type\tinvalid\n");
    CHECK(suzu_sync_now(g_ev.sync, peer.c_str(), "", 0) == SUZU_OK);
    CHECK(wait_synced(1, 1));
    CHECK(field(g_ev.last_synced, "userdb_sent") == "false");
    CHECK(!field(g_ev.last_synced, "error").empty());
    CHECK(suzu_core_deploy_state(core) == SUZU_DEPLOY_IDLE);
    CHECK(suzu_core_sync_user_data(core) == SUZU_OK);
    wait_idle(core);
    CHECK(suzu_core_deploy_state(core) == SUZU_DEPLOY_IDLE);
    CHECK(fs::remove(broken));

    // 排除故障后，等连接重新接上，保留原会话重试。
    CHECK(wait_links(2));
    CHECK(suzu_sync_now(g_ev.sync, peer.c_str(), "", 0) == SUZU_OK);
    CHECK(wait_synced(2, 1));
    radio->last();
    suzu_sync_destroy(g_ev.sync);
    radio.reset();
    suzu_session_destroy(live);
    suzu_core_destroy(core);
    CHECK(sync_ok == 0 && sync_failed == 1 && deploy_failed == 0);

    int status = 0;
    waitpid(child, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    return g_failures == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "用法：%s <临时测试目录>\n", argv[0]);
        return 2;
    }
    const fs::path root = fs::u8path(argv[1]);
    std::error_code ec;
    fs::remove_all(root, ec);
    setup_shared(root / "shared");
    fs::create_directories(root / "a");
    fs::create_directories(root / "b");
    std::signal(SIGPIPE, SIG_IGN);
    for (auto & r : g_radio)
        if (::socketpair(AF_UNIX, SOCK_STREAM, 0, r) != 0) return 2;
    std::fflush(nullptr);
    const pid_t child = fork();   // 在创建任何核心之前分出 B
    if (child < 0) return 2;
    for (auto & r : g_radio) ::close(r[child == 0 ? 0 : 1]);   // 只留自己那一头，一端没了另一端才知道
    if (child == 0) _exit(run_b(root));
    const int rc = run_a(root, child);
    std::printf(rc == 0 ? "sync_rime_test: OK\n" : "sync_rime_test: FAILED\n");
    return rc;
}
