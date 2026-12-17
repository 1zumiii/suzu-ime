// 熔断器、设置读写与最小 JSON 的单元测试。直接编译 src/ 里的源文件，不经过动态库。
// 用法：suzu_core_unit_tests <临时目录>（目录会被清空重建）
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "ai/ai_breaker.h"
#include "ai/ctxlink_host.h"
#include "platform/ctxlink.h"
#include "suzu_core.h"
#include "util/json_lite.h"
#include "settings/migration/migration_manager.h"
#include "settings/models/model_manager.h"
#include "settings/pleroma.h"
#include "settings/settings.h"
#include "lexicon/lexicon_sources.h"
#include "logic/runtime_overrides.h"
#include "dicts/dict_pack.h"
#include "dicts/user_dicts.h"

namespace fs = std::filesystem;
using namespace suzu::input;

namespace {

int g_failed = 0, g_checks = 0;
const char * g_case = "";

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        g_checks++;                                                                       \
        if (!(cond)) {                                                                    \
            g_failed++;                                                                   \
            std::fprintf(stderr, "FAIL [%s] %s:%d: %s\n", g_case, __FILE__, __LINE__, #cond); \
        }                                                                                 \
    } while (0)

#define CHECK_EQ(a, b)                                                                              \
    do {                                                                                            \
        g_checks++;                                                                                 \
        auto va_ = (a);                                                                             \
        auto vb_ = (b);                                                                             \
        if (!(va_ == vb_)) {                                                                        \
            g_failed++;                                                                             \
            std::ostringstream o_;                                                                  \
            o_ << va_ << " != " << vb_;                                                             \
            std::fprintf(stderr, "FAIL [%s] %s:%d: %s == %s (%s)\n", g_case, __FILE__, __LINE__, #a, #b, \
                         o_.str().c_str());                                                         \
        }                                                                                           \
    } while (0)

fs::path g_root;

fs::path fresh_dir(const char * name) {
    fs::path p = g_root / name;
    fs::remove_all(p);
    fs::create_directories(p);
    return p;
}

std::string slurp(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream o;
    o << in.rdbuf();
    return o.str();
}

void spit(const fs::path & p, const std::string & s) {
    fs::create_directories(p.parent_path());
    {
        std::ofstream out(p, std::ios::binary);
        out << s;
    }
    // Windows CI 虚拟机的文件系统时间戳粒度可达 15.6 ms：同毫秒内覆写或删后重建同体积文件时，
    // last_write_time 可能不变，导致按 mtime 失效的哈希缓存假命中。保证同一路径每次写入的 mtime 严格递增
    static std::unordered_map<std::string, fs::file_time_type> prev_mtime;
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    if (!ec) {
        const std::string key = p.lexically_normal().u8string();
        auto it = prev_mtime.find(key);
        if (it != prev_mtime.end() && t <= it->second) {
            t = it->second + std::chrono::seconds(1);
            fs::last_write_time(p, t, ec);
        }
        prev_mtime[key] = t;
    }
}

char marker(const fs::path & dir) {
    std::string s = slurp(dir / AiBreaker::run_file_name());
    return s.empty() ? 0 : s[0];
}

// ---------------------------------------------------------------- 熔断器

struct Harness {
    fs::path dir;
    int64_t clock = 1'700'000'000'000;
    std::vector<bool> applied;
    std::vector<int64_t> pauses;     // 每次 pause 钩子收到的毫秒数
    std::vector<bool> faults;        // 每次 set_fault 钩子收到的值
    double stall = 0;                // 假引擎：正在算的任务多久没有进展
    bool running = false;            // 假引擎：工作线程是否在算任务
    int changed = 0;
    BreakerPolicy policy;

    explicit Harness(fs::path d) : dir(std::move(d)) {
        policy.crash_threshold = 3;
        policy.soft_threshold = 4;
        policy.pause_first_ms = 1'000;
        policy.pause_max_ms = 6'000;    // 1、2、4、6 秒
        policy.hang_ms = 10'000;
        policy.stable_ms = 10'000;
    }
    std::unique_ptr<AiBreaker> make(const std::string & build = "b1", bool available = true) {
        AiBreaker::Hooks h;
        h.now_ms = [this] { return clock; };
        h.apply = [this](bool a) { applied.push_back(a); };
        h.pause = [this](int64_t ms) { pauses.push_back(ms); };
        h.set_fault = [this](bool on) { faults.push_back(on); };
        h.stall_ms = [this] { return stall; };
        h.job_running = [this] { return running; };
        h.changed = [this] { changed++; };
        return std::make_unique<AiBreaker>(dir.u8string(), build, available, policy, std::move(h));
    }
};

void timeouts(AiBreaker & b, int n) {
    for (int i = 0; i < n; i++) b.on_outcome(BreakerOutcome::Timeout);
}

// 机器忙：慢但在推进。只暂停，不卸载模型（apply 不变），不依赖激活，暂停逐级加长、封顶，拿到结果就清零
void test_breaker_busy() {
    g_case = "breaker_busy";
    Harness h(fresh_dir("busy"));
    auto b = h.make();
    CHECK(b->start());
    CHECK_EQ(h.applied.size(), (size_t)1);
    CHECK(h.applied.back());
    CHECK_EQ(marker(h.dir), 'A');

    // 交互超时：不连续就只计数
    timeouts(*b, 3);
    b->on_outcome(BreakerOutcome::Ok);
    b->on_outcome(BreakerOutcome::Other);
    timeouts(*b, 3);
    CHECK(!b->status().busy);
    CHECK_EQ(b->status().consecutive_timeouts, 3u);
    CHECK(h.pauses.empty());

    // 连续 4 次：暂停 1 秒，模型不动
    h.stall = 300;   // 任务在推进（远小于 hang_ms）
    b->on_outcome(BreakerOutcome::Timeout);
    BreakerStatus s = b->status();
    CHECK(s.busy);
    CHECK(s.allowed);
    CHECK(s.trip == BreakerTrip::None);
    CHECK_EQ(s.busy_until_unix_ms, h.clock + 1'000);
    CHECK_EQ(h.pauses.size(), (size_t)1);
    CHECK_EQ(h.pauses.back(), (int64_t)1'000);
    CHECK_EQ(h.applied.size(), (size_t)1);      // 没有关闭或卸载
    CHECK(h.faults.empty());
    CHECK_EQ(h.changed, 1);
    CHECK_EQ(marker(h.dir), 'A');

    // 暂停期间请求立即返回（Other），不影响状态；到点后不用激活，状态自动回到不忙
    b->on_outcome(BreakerOutcome::Other);
    h.clock += 1'000;
    CHECK(!b->status().busy);

    // 试探：一次超时就进入下一档（2 秒），之后 4、6、6 秒封顶
    const int64_t expect[] = {2'000, 4'000, 6'000, 6'000};
    for (int64_t ms : expect) {
        b->on_outcome(BreakerOutcome::Timeout);
        CHECK_EQ(h.pauses.back(), ms);
        CHECK(b->status().busy);
        h.clock += ms;
    }
    CHECK_EQ(b->status().pause_level, 5u);

    // 负载恢复：试探拿到结果，立即恢复，档位清零，下一次要重新攒满 4 次超时
    const int changed_before = h.changed;
    b->on_outcome(BreakerOutcome::Ok);
    s = b->status();
    CHECK(!s.busy);
    CHECK_EQ(s.pause_level, 0u);
    CHECK_EQ(h.pauses.back(), (int64_t)0);   // 取消引擎侧的暂停
    CHECK_EQ(h.changed, changed_before + 1);
    timeouts(*b, 3);
    CHECK(!b->status().busy);
    b->on_outcome(BreakerOutcome::Timeout);
    CHECK_EQ(h.pauses.back(), (int64_t)1'000);

    // 忙不写盘、不跨进程：新进程不忙
    CHECK(slurp(h.dir / AiBreaker::state_file_name()).find("trip=0") != std::string::npos);
    b->clean_exit();
    auto b2 = h.make();
    b2->start();
    CHECK(!b2->status().busy);
    CHECK_EQ(b2->status().consecutive_timeouts, 0u);
}

// 疑似卡死：只看进展，不看墙钟。关闸门、请求取消；任务退出前不恢复，退出后先暂停最长一档再试探
void test_breaker_stall() {
    g_case = "breaker_stall";
    Harness h(fresh_dir("stall"));
    auto b = h.make();
    b->start();

    // 墙钟很长但有进展（stall 小）：只算忙
    h.running = true;
    h.stall = 9'999;
    timeouts(*b, 4);
    CHECK(b->status().busy);
    CHECK(b->status().trip == BreakerTrip::None);
    CHECK(h.faults.empty());
    h.clock += 1'000;

    // 进展停了 10 秒：卡死
    h.stall = 10'000;
    b->on_outcome(BreakerOutcome::Timeout);
    BreakerStatus s = b->status();
    CHECK(s.trip == BreakerTrip::Stalled);
    CHECK(!s.busy);
    CHECK(s.allowed);                       // 用户开关与模型都不动
    CHECK_EQ(s.tripped_at_unix_ms, h.clock);
    CHECK_EQ(h.faults.size(), (size_t)1);
    CHECK(h.faults.back());
    CHECK_EQ(h.applied.size(), (size_t)1);  // 没有卸载
    CHECK_EQ(s.total_stalls, 1u);

    // 取消失败、任务仍在算：激活、请求、手动恢复都不解除闸门
    h.clock += 60'000;
    b->on_activate();
    b->on_outcome(BreakerOutcome::Other);
    b->reset();
    CHECK(b->status().trip == BreakerTrip::Stalled);
    CHECK_EQ(h.faults.size(), (size_t)1);

    // 卡死不跨进程（新进程是新线程），累计计数跨进程
    {
        Harness h2(h.dir);
        auto other = h2.make();
        other->start();
        CHECK(other->status().trip == BreakerTrip::None);
        CHECK_EQ(other->status().total_stalls, 1u);
        other->clean_exit();
    }

    // 旧任务终于退出：下一次请求时解除闸门，先暂停最长一档（6 秒）
    h.running = false;
    h.stall = 0;
    const int changed_before = h.changed;
    b->on_outcome(BreakerOutcome::Other);
    s = b->status();
    CHECK(s.trip == BreakerTrip::None);
    CHECK_EQ(h.faults.back(), false);
    CHECK(s.busy);
    CHECK_EQ(h.pauses.back(), (int64_t)6'000);
    CHECK_EQ(h.changed, changed_before + 1);
    h.clock += 6'000;
    b->on_outcome(BreakerOutcome::Ok);
    CHECK(!b->status().busy);

    // 激活也能解除闸门；手动恢复在任务已退出时立即放行，不等暂停
    h.running = true;
    h.stall = 20'000;
    b->on_outcome(BreakerOutcome::Timeout);
    CHECK(b->status().trip == BreakerTrip::Stalled);
    h.running = false;
    b->on_activate();
    CHECK(b->status().trip == BreakerTrip::None);
    CHECK(b->status().busy);
    h.running = true;
    b->on_outcome(BreakerOutcome::Timeout);   // 还在暂停的试探期：stall 仍然很大，再次卡死
    CHECK(b->status().trip == BreakerTrip::Stalled);
    h.running = false;
    b->reset();
    CHECK(b->status().trip == BreakerTrip::None);
    CHECK(!b->status().busy);
    CHECK_EQ(h.pauses.back(), (int64_t)0);
    // 显式异步延后（Deferred）：正常推进时不触发软暂停，但工作线程真卡死时仍立即触发 Stalled
    h.running = true;
    h.stall = 100;
    for (int i = 0; i < 10; i++) b->on_outcome(BreakerOutcome::Deferred);
    CHECK(!b->status().busy);
    CHECK(b->status().trip == BreakerTrip::None);
    h.stall = 20'000;
    b->on_outcome(BreakerOutcome::Deferred);
    CHECK(b->status().trip == BreakerTrip::Stalled);
    h.running = false;
    b->reset();
    CHECK(b->status().trip == BreakerTrip::None);

    b->clean_exit();
}

void test_breaker_crashes() {
    g_case = "breaker_crashes";
    Harness h(fresh_dir("crashes"));
    // 三次“AI 开着时没有干净退出”
    for (uint32_t i = 0; i < 3; i++) {
        auto b = h.make();
        b->start();
        CHECK_EQ(b->status().consecutive_crashes, i);
        CHECK(b->status().allowed);
        CHECK_EQ(marker(h.dir), 'A');
        // 不调用 clean_exit，相当于崩溃
    }
    {
        auto b = h.make();
        b->start();
        BreakerStatus s = b->status();
        CHECK_EQ(s.consecutive_crashes, 3u);
        CHECK(s.trip == BreakerTrip::Crashes);
        CHECK(!s.allowed);
        CHECK_EQ(h.applied.back(), false);
        CHECK_EQ(marker(h.dir), 'R');
        CHECK_EQ(h.changed, 0);   // 启动时的状态不算变化，由前端主动读取
        // 熔断中激活不会自动重试
        h.clock += 24LL * 3600 * 1000;
        b->on_activate();
        CHECK(!b->status().allowed);
    }
    // AI 关着时再崩溃不计数：不会因为一直崩溃而越记越多
    {
        auto b = h.make();
        b->start();
        CHECK_EQ(b->status().consecutive_crashes, 3u);
        CHECK(b->status().trip == BreakerTrip::Crashes);
        // 手动恢复
        b->reset();
        CHECK(b->status().allowed);
        CHECK_EQ(b->status().consecutive_crashes, 0u);
        CHECK_EQ(h.applied.back(), true);
        CHECK_EQ(h.changed, 1);
        b->clean_exit();
        CHECK_EQ(marker(h.dir), 'C');
    }
    {
        auto b = h.make();
        b->start();
        CHECK_EQ(b->status().consecutive_crashes, 0u);
        CHECK(b->status().allowed);
        b->mark_planned_exit();   // 升级重启
        CHECK_EQ(marker(h.dir), 'P');
    }
    {
        auto b = h.make();
        b->start();
        CHECK_EQ(b->status().consecutive_crashes, 0u);   // 计划内退出不算崩溃
    }
    {
        auto b = h.make();
        b->start();
        CHECK_EQ(b->status().consecutive_crashes, 1u);   // 上面那次没有干净退出
        b->clean_exit();
    }
    {
        auto b = h.make();
        b->start();
        CHECK_EQ(b->status().consecutive_crashes, 1u);   // 干净退出不计数，也不清零
    }
    {
        // 稳定运行够久：清零
        auto b = h.make();
        b->start();
        CHECK_EQ(b->status().consecutive_crashes, 2u);
        h.clock += 9'999;
        b->on_outcome(BreakerOutcome::Ok);
        CHECK_EQ(b->status().consecutive_crashes, 2u);
        h.clock += 1;
        b->on_outcome(BreakerOutcome::Ok);
        CHECK_EQ(b->status().consecutive_crashes, 0u);
        CHECK(slurp(h.dir / AiBreaker::state_file_name()).find("crashes=0") != std::string::npos);
    }
}

// 崩溃熔断关着：崩溃只记累计数，不熔断；运行中关掉开关解除已有熔断
void test_breaker_crash_trip_off() {
    g_case = "breaker_crash_trip_off";
    Harness h(fresh_dir("tripoff"));
    h.policy.crash_trip = false;
    for (int i = 0; i < 5; i++) {
        auto b = h.make();
        b->start();
        CHECK(b->status().trip == BreakerTrip::None);
        CHECK(b->status().allowed);
        CHECK_EQ(b->status().consecutive_crashes, 0u);
    }
    {
        auto b = h.make();
        b->start();
        CHECK_EQ(b->status().total_crashes, 5u);
    }
    Harness h2(fresh_dir("tripon"));
    for (int i = 0; i < 4; i++) {
        auto b = h2.make();
        b->start();
    }
    auto b = h2.make();
    b->start();
    CHECK(b->status().trip == BreakerTrip::Crashes);
    CHECK(!b->status().allowed);
    const int before = h2.changed;
    b->set_crash_trip(false);
    CHECK(b->status().trip == BreakerTrip::None);
    CHECK(b->status().allowed);
    CHECK_EQ(b->status().consecutive_crashes, 0u);
    CHECK_EQ(h2.applied.back(), true);
    CHECK_EQ(marker(h2.dir), 'A');
    CHECK(h2.changed > before);
    CHECK(slurp(h2.dir / AiBreaker::state_file_name()).find("trip=0") != std::string::npos);
    b->clean_exit();
    {
        // 已有熔断状态文件，开关关着启动：直接解除
        Harness h3(fresh_dir("tripfile"));
        for (int i = 0; i < 5; i++) { auto x = h3.make(); x->start(); }
        h3.policy.crash_trip = false;
        auto x = h3.make();
        x->start();
        CHECK(x->status().trip == BreakerTrip::None);
        CHECK(x->status().allowed);
    }
}

void test_breaker_build_and_switch() {
    g_case = "breaker_build_and_switch";
    Harness h(fresh_dir("build"));
    for (int i = 0; i < 4; i++) {
        auto b = h.make("old");
        b->start();
    }
    {
        auto b = h.make("old");
        b->start();
        CHECK(b->status().trip == BreakerTrip::Crashes);
    }
    {
        // 新构建：给一次机会
        auto b = h.make("new");
        b->start();
        CHECK(b->status().trip == BreakerTrip::None);
        CHECK(b->status().allowed);
        CHECK_EQ(b->status().consecutive_crashes, 0u);
        // 用户关掉 AI：不发请求，崩溃也不计
        b->set_user_enabled(false);
        CHECK(!b->status().allowed);
        CHECK_EQ(h.applied.back(), false);
        CHECK_EQ(marker(h.dir), 'R');
        CHECK_EQ(h.changed, 1);
    }
    {
        auto b = h.make("new");
        b->start();
        CHECK(!b->status().user_enabled);   // 开关跨进程保留
        CHECK_EQ(b->status().consecutive_crashes, 0u);
        b->set_user_enabled(true);
        CHECK(b->status().allowed);
        CHECK_EQ(marker(h.dir), 'A');
        b->clean_exit();
    }
    {
        // 不含推理核心的构建：永远不允许，也不计崩溃
        Harness h2(fresh_dir("noai"));
        for (int i = 0; i < 5; i++) {
            auto b = h2.make("b", false);
            b->start();
            CHECK(!b->status().allowed);
            CHECK_EQ(b->status().consecutive_crashes, 0u);
        }
    }
    {
        // 状态目录不可用：start 报告失败，熔断仍在内存里工作
        Harness h3(g_root / "missing" / "dir");
        auto b = h3.make();
        CHECK(!b->start());
        CHECK(b->status().allowed);
        CHECK(!b->status().persisted);
        timeouts(*b, 4);
        CHECK(b->status().busy);
        b->mark_planned_exit();   // 没有打开的文件也不出错
        b->clean_exit();
    }
    {
        // 诊断 JSON 是合法的一层对象以外的结构，至少能找到关键字段
        Harness h4(fresh_dir("diag"));
        auto b = h4.make();
        b->start();
        std::string d = b->diagnostics_json();
        CHECK(d.front() == '{' && d.back() == '}');
        CHECK(d.find("\"trip\":\"none\"") != std::string::npos);
        CHECK(d.find("\"soft_threshold\":4") != std::string::npos);
    }
}

// ---------------------------------------------------------------- JSON

void test_json() {
    g_case = "json";
    std::vector<std::pair<std::string, json::Value>> kv;
    std::string err;
    CHECK(json::parse_flat_object(R"( {"a": 1.5, "b": true, "c": null, "d": "x\"\u4e2d\ud83d\ude00", "e": [1, {"f": 2}], "a": -2e1} )", &kv, &err));
    CHECK_EQ(kv.size(), (size_t)5);
    CHECK_EQ(kv[0].first, std::string("a"));
    CHECK_EQ(kv[0].second.num, -20.0);   // 重复的键取最后一个
    CHECK(kv[1].second.kind == json::Value::Bool && kv[1].second.b);
    CHECK(kv[2].second.kind == json::Value::Null);
    CHECK_EQ(kv[3].second.str, std::string("x\"中😀"));
    CHECK(kv[4].second.kind == json::Value::Nested);
    CHECK(json::parse_flat_object("{}", &kv, &err) && kv.empty());
    for (const char * bad : {"", "[]", "{", "{\"a\"}", "{\"a\":}", "{\"a\":1,}", "{\"a\":01}", "{\"a\":1} x", "{\"a\":tru}",
                             "{\"a\":\"\\ud800\"}", "{a:1}", "{\"a\":1 \"b\":2}"}) {
        bool ok = json::parse_flat_object(bad, &kv, &err);
        CHECK(!ok);
        if (ok) std::fprintf(stderr, "  accepted: %s\n", bad);
    }
    CHECK_EQ(json::quote("a\n\"\\\x01"), std::string("\"a\\n\\\"\\\\\\u0001\""));
    CHECK_EQ(json::number(0.05), std::string("0.05"));
    CHECK_EQ(json::number(72), std::string("72"));
}

// ---------------------------------------------------------------- 设置

const char * kCustom =
    "patch:\n"
    "  \"engine/filters/@before 4\": lua_filter@*recent_boost_filter\n"
    "  recent_boost_filter:\n"
    "    idx: 2             # 提升到第几个候选位置\n"
    "    window_hours: 72\n"
    "  llm_rerank:\n"
    "    max_candidates: 10   # 注释里有冒号: 不影响\n"
    "    unified:\n"
    "      alpha: 0.05\n"
    "      top_gate: 2.5\n";

const char * kBuilt =
    "__build_info:\n"
    "  rime_version: 1.16.0\n"
    "llm_rerank:\n"
    "  badge: \"◇\"\n"
    "  max_candidates: 12\n"
    "  stage2: false\n"
    "  unified:\n"
    "    alpha: 0.05\n"
    "    top_gate: 2.5\n"
    "    pg: 2.5\n"
    "recent_boost_filter:\n"
    "  idx: 2\n"
    "  window_hours: 72\n"
    "switches:\n"
    "  - name: ascii_mode\n"
    "    states: [中, Ａ]\n";

std::string read_settings(const fs::path & dir) {
    std::string j;
    CHECK_EQ(settings::read_json(dir.u8string(), &j), SUZU_OK);
    return j;
}

void test_settings_describe_and_read() {
    g_case = "settings_read";
    std::string d = settings::describe_json();
    CHECK(d.front() == '[' && d.back() == ']');
    size_t n = 0;
    for (size_t p = d.find("\"key\":"); p != std::string::npos; p = d.find("\"key\":", p + 1)) n++;
    CHECK_EQ(n, (size_t)42);
    // 只在一端有的字段：快捷键、崩溃保护、中英混输只在桌面端，选错修正提示只在 Android；其余三端共用
    {
        const std::string a = settings::describe_json({}, settings::kAndroid);
        size_t na = 0;
        for (size_t p = a.find("\"key\":"); p != std::string::npos; p = a.find("\"key\":", p + 1)) na++;
        CHECK_EQ(na, (size_t)30);
        CHECK(a.find("llm_rerank/mixed_") == std::string::npos && a.find("key_binder/") == std::string::npos);
        CHECK(a.find("suzu_ai/crash_breaker") == std::string::npos && a.find(settings::kHwAccelPath) == std::string::npos);
        CHECK(a.find(R"("key":"suzu_fix/hint","group":"输入编辑","type":"bool")") != std::string::npos);
        CHECK(a.find(R"("key":"suzu_fix/hint_pause")") != std::string::npos);
        CHECK(d.find("suzu_fix/hint") == std::string::npos);
        CHECK(d.find("suzu_fix/predict") == std::string::npos);   // 联想只在 Android，是实验功能
        CHECK(a.find(R"(点按即可上屏。","default":true,"experimental":true,"safe":true})") != std::string::npos);
        for (const char * k : {"llm_rerank/generate", "suzu_personal/recent", "suzu_personal/pairs", "suzu_personal/corr",
                               "llm_rerank/unified/top_gate"}) {
            const std::string key = std::string("\"key\":\"") + k + "\"";
            CHECK(a.find(key) != std::string::npos);
            CHECK(d.find(key) != std::string::npos);
        }
        // GPU 加速跟设备走，备份与同步不带
        const size_t hw = d.find(R"("key":"suzu_ai/hw_accel")");
        CHECK(hw != std::string::npos);
        CHECK(d.substr(hw, d.find('}', hw) - hw).find(R"("device":true)") != std::string::npos);
        CHECK(d.find(R"("device":true)") == d.rfind(R"("device":true)"));
    }
    CHECK(d.find(R"("key":"suzu_ai/fuzzy_penalty","group":"AI 排序","type":"float")") != std::string::npos);
    // 硬件加速：没有 GPU 后端时不列出；设备不满足要求时置灰并换说明
    {
        settings::DeviceAvailability hide;
        hide.hidden.push_back(settings::kHwAccelPath);
        CHECK(settings::describe_json(hide).find(settings::kHwAccelPath) == std::string::npos);
        settings::DeviceAvailability off;
        off.unavailable.emplace_back(settings::kHwAccelPath, "当前设备不满足要求");
        const std::string o = settings::describe_json(off);
        const size_t at = o.find(R"("key":"suzu_ai/hw_accel")");
        CHECK(at != std::string::npos);
        const std::string item = o.substr(at, o.find('}', at) - at);
        CHECK(item.find(R"("help":"当前设备不满足要求")") != std::string::npos);
        CHECK(item.find(R"("available":false)") != std::string::npos);
        CHECK(item.find("experimental") == std::string::npos);   // GPU 加速不再标为实验功能
        CHECK(d.find(R"("key":"suzu_ai/crash_breaker","group":"AI 重排","type":"bool","label":"崩溃保护")") != std::string::npos);
        CHECK(d.find(R"("available":false)") == std::string::npos);
    }
    CHECK(d.find(R"("key":"llm_rerank/unified/stick")") != std::string::npos);
    // 个人习惯的两项接到统一排序实际读取的键上，短词门控单列一项
    CHECK(d.find(R"("key":"llm_rerank/unified/pg")") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/unified/fb")") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/unified/short_gate")") != std::string::npos);
    CHECK(d.find("pair_gamma") == std::string::npos && d.find("freq_beta") == std::string::npos);
    CHECK(d.find(R"("key":"emoji_defer_filter/min_position","group":"候选显示","type":"int")") != std::string::npos);
    CHECK(d.find(R"("key":"key_binder/drop_cand","group":"快捷键","type":"key")") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/mixed_ambiguous","group":"中英混输","type":"bool")") != std::string::npos);
    CHECK(d.find(R"("default":false,"safe":true})") != std::string::npos);
    CHECK(d.find(R"("key":"suzu_fix/cursor_swap","group":"输入编辑","type":"bool")") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/typo","group":"输入编辑","type":"bool")") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/lattice_async","group":"AI 重排","type":"bool")") != std::string::npos);
    CHECK(d.find(R"("default":true,"safe":true})") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/long_sentence_keep")") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/stage2","group":"AI 重排","type":"bool")") != std::string::npos);
    CHECK(d.find(R"("default":1.5,"min":0,"max":10,"step":0.1)") != std::string::npos);
    // 退格撤回时限：AI 与排序页（不是 safe），0～10 秒，默认 3
    CHECK(d.find(R"("key":"recent_boost_filter/undo_seconds","group":"最近用过的词","type":"int")") != std::string::npos);
    CHECK(d.find(R"("default":3,"min":0,"max":10,"step":1)") != std::string::npos);

    fs::path dir = fresh_dir("settings_read");
    // 空目录：内置默认值
    std::string j = read_settings(dir);
    CHECK(j.find(R"("llm_rerank/unified/top_gate":1.5)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/stage2":true)") != std::string::npos);
    CHECK(j.find(R"("recent_boost_filter/window_hours":72)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/unified/short_gate":2.5)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/unified/pg":1.5)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/unified/fb":0)") != std::string::npos);
    // 有编译产物：取生效值
    spit(dir / "build" / "rime_ice.schema.yaml", kBuilt);
    j = read_settings(dir);
    CHECK(j.find(R"("llm_rerank/unified/top_gate":2.5)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/max_candidates":12)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/unified/pg":2.5)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/stage2":false)") != std::string::npos);
    // 覆盖值优先（Python 设置页写出的格式，带注释、引号）
    spit(dir / "suzu_settings.yaml",
         "# 由 Suzu 设置页生成\npatch:\n  \"llm_rerank/unified/top_gate\": 3.0\n  \"llm_rerank/stage2\": true  # 注释\n"
         "  \"llm_rerank/unknown\": 1\n  \"recent_boost_filter/idx\": abc\n");
    j = read_settings(dir);
    CHECK(j.find(R"("llm_rerank/unified/top_gate":3)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/stage2":true)") != std::string::npos);
    CHECK(j.find(R"("recent_boost_filter/idx":2)") != std::string::npos);   // 写坏的值回落到生效值
    CHECK(j.find("unknown") == std::string::npos);
    // “提升到第几位”去掉了 1：旧文件里的 1 读成 2
    spit(dir / "suzu_settings.yaml", "patch:\n  \"recent_boost_filter/idx\": 1\n");
    j = read_settings(dir);
    CHECK(j.find(R"("recent_boost_filter/idx":2)") != std::string::npos);

    std::string tmp;
    CHECK_EQ(settings::read_json((g_root / "no_such_dir").u8string(), &tmp), SUZU_E_NOT_FOUND);
}

void test_mixed_mode_settings() {
    g_case = "mixed_mode_settings";
    const std::string d = settings::describe_json();
    CHECK(d.find(R"("key":"llm_rerank/mixed_mode","group":"中英混输","type":"choice","label":"混输模式")") != std::string::npos);
    CHECK(d.find(R"("help":"","default":1,"safe":true,"options":["关闭","仅大写开头","大小写"],"option_help":["关闭：不识别拼音中混入的英文单词。",)") !=
          std::string::npos);
    CHECK(d.find(R"(如 Claude、bug，偶尔可能将拼音误识别为英文。"],"min":0,"max":2,"step":1})") != std::string::npos);
    // 混输模式排在增强英文识别前面
    CHECK(d.find("llm_rerank/mixed_mode") < d.find("llm_rerank/mixed_ambiguous"));

    // 新装：没有编译产物，写默认值 1；再调用不改
    auto fresh = fresh_dir("mixed_mode_new");
    CHECK(settings::init_mixed_mode(fresh.u8string(), settings::kDesktop));
    CHECK(slurp(fresh / "suzu_settings.yaml").find("\"llm_rerank/mixed_mode\": 1") != std::string::npos);
    spit(fresh / "build" / "rime_ice.schema.yaml", kBuilt);
    CHECK(!settings::init_mixed_mode(fresh.u8string(), settings::kDesktop));
    CHECK(read_settings(fresh).find(R"("llm_rerank/mixed_mode":1)") != std::string::npos);

    // 老用户：编过方案、没写过这一项，写 2 保持原来的行为，已有的覆盖值保留
    auto old = fresh_dir("mixed_mode_old");
    spit(old / "build" / "rime_ice.schema.yaml", kBuilt);
    spit(old / "suzu_settings.yaml", "patch:\n  \"llm_rerank/unified/top_gate\": 3.0\n");
    CHECK(settings::init_mixed_mode(old.u8string(), settings::kDesktop));
    CHECK(read_settings(old).find(R"("llm_rerank/mixed_mode":2)") != std::string::npos);
    CHECK(read_settings(old).find(R"("llm_rerank/unified/top_gate":3)") != std::string::npos);

    // 只有 installation.yaml（编译产物可能不在用户目录）：也是老用户
    auto inst = fresh_dir("mixed_mode_installation");
    spit(inst / "installation.yaml", "installation_id: \"x\"\n");
    CHECK(settings::init_mixed_mode(inst.u8string(), settings::kDesktop));
    CHECK(read_settings(inst).find(R"("llm_rerank/mixed_mode":2)") != std::string::npos);

    // Android 老用户：设置页没有这一项，同样写关闭，写进 suzu_rank.yaml
    auto android = fresh_dir("mixed_mode_android");
    spit(android / "build" / "suzu.schema.yaml", "llm_rerank:\n  max_candidates: 10\n");
    CHECK(settings::init_mixed_mode(android.u8string(), settings::kAndroid));
    CHECK(slurp(android / "suzu_rank.yaml").find("\"llm_rerank/mixed_mode\": 0") != std::string::npos);

    // Android 新装默认关闭，设置页不列出这一项
    auto android_new = fresh_dir("mixed_mode_android_new");
    CHECK(settings::init_mixed_mode(android_new.u8string(), settings::kAndroid));
    CHECK(slurp(android_new / "suzu_rank.yaml").find("\"llm_rerank/mixed_mode\": 0") != std::string::npos);
    CHECK(settings::describe_json({}, settings::kAndroid).find("llm_rerank/mixed_mode") == std::string::npos);   // Android 设置页不列出
    {
        std::string err;
        CHECK_EQ(settings::write_json(android_new.u8string(), R"({"llm_rerank/mixed_mode":2})", &err, settings::kAndroid), SUZU_OK);
        CHECK_EQ(settings::write_json(android_new.u8string(), R"({"llm_rerank/mixed_mode":null})", &err, settings::kAndroid), SUZU_OK);
        CHECK(slurp(android_new / "suzu_rank.yaml").find("\"llm_rerank/mixed_mode\": 0") != std::string::npos);
    }

    // 目录还不存在（新装首次启动）：建好目录再写
    auto missing = g_root / "mixed_mode_missing" / "user";
    std::error_code ec;
    fs::remove_all(missing.parent_path(), ec);
    CHECK(settings::init_mixed_mode(missing.u8string(), settings::kDesktop));
    CHECK(read_settings(missing).find(R"("llm_rerank/mixed_mode":1)") != std::string::npos);

    // 取值只能是 0～2 的整数
    std::string errors;
    CHECK_EQ(settings::write_json(fresh.u8string(), R"({"llm_rerank/mixed_mode":0})", &errors), SUZU_OK);
    CHECK(read_settings(fresh).find(R"("llm_rerank/mixed_mode":0)") != std::string::npos);
    CHECK_EQ(settings::write_json(fresh.u8string(), R"({"llm_rerank/mixed_mode":3})", &errors), SUZU_E_VALIDATION);
    CHECK_EQ(settings::write_json(fresh.u8string(), R"({"llm_rerank/mixed_mode":1.5})", &errors), SUZU_E_VALIDATION);
    CHECK_EQ(settings::write_json(fresh.u8string(), R"({"llm_rerank/mixed_mode":true})", &errors), SUZU_E_VALIDATION);
    // 恢复默认：写回 1
    CHECK_EQ(settings::write_json(fresh.u8string(), R"({"llm_rerank/mixed_mode":null})", &errors), SUZU_OK);
    CHECK(read_settings(fresh).find(R"("llm_rerank/mixed_mode":1)") != std::string::npos);
}

void test_fuzzy_settings() {
    g_case = "fuzzy_settings";
    auto dir = fresh_dir(g_case);
    const auto file = dir / "suzu_settings.yaml";
    const auto custom = dir / "rime_ice.custom.yaml";
    const std::string patch = "patch:\n  \"speller/algebra/+\": [derive/^foo/bar/]\n";
    spit(custom, patch);
    spit(file, "patch:\n  \"llm_rerank/unified/stick\": 1.2\n");
    std::string errors;
    CHECK(read_settings(dir).find("\"llm_rerank/unified/fp\":false") != std::string::npos);
    CHECK(read_settings(dir).find("\"suzu_ai/fuzzy_penalty\":3") != std::string::npos);
    spit(file, "patch:\n  \"llm_rerank/unified/fp\": 2\n  \"suzu_fuzzy/nl\": true\n  \"llm_rerank/unified/stick\": 1.2\n");
    CHECK(read_settings(dir).find("\"llm_rerank/unified/fp\":true") != std::string::npos);
    for (auto value : {"0", "0.5", "3"}) {
        CHECK_EQ(settings::write_json(dir.u8string(), std::string("{\"suzu_ai/fuzzy_penalty\":") + value + "}", &errors), SUZU_OK);
        CHECK(slurp(file).find(std::string("\"llm_rerank/unified/fp\": ") + value) != std::string::npos);
        CHECK(slurp(file).find("derive/^n/l/") != std::string::npos);
        CHECK(read_settings(dir).find(std::string("\"suzu_ai/fuzzy_penalty\":") + value) != std::string::npos);
    }
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_ai/fuzzy_penalty":-1})", &errors), SUZU_E_VALIDATION);
    for (int mask = 7; mask >= 0; --mask) {
        auto flag = [&](int bit) { return mask & bit ? "true" : "false"; };
        std::string changes = std::string("{\"suzu_fuzzy/nl\":") + flag(1) +
            ",\"suzu_fuzzy/rl\":" + flag(2) + ",\"suzu_fuzzy/fh\":" + flag(4) + "}";
        CHECK_EQ(settings::write_json(dir.u8string(), changes, &errors), SUZU_OK);
        CHECK_EQ(settings::write_json(dir.u8string(), std::string("{\"llm_rerank/unified/fp\":") + flag(1) + "}", &errors), SUZU_OK);
        auto yaml = slurp(file);
        auto state = read_settings(dir);
        CHECK(state.find(std::string("\"llm_rerank/unified/fp\":") + flag(1)) != std::string::npos);
        CHECK(yaml.find(mask & 1 ? "\"llm_rerank/unified/fp\": 2" : "\"llm_rerank/unified/fp\": 3") != std::string::npos);
        // 音对只在 AI 模糊音增强（fp=2，本例随 mask 第 1 位）打开时写入拼写规则
        const bool on = mask & 1;
        CHECK((yaml.find("speller/algebra/+") != std::string::npos) == (on && mask != 0));
        int bit = 1;
        for (std::string pair : {"nl", "rl", "fh"}) {
            CHECK(state.find("\"suzu_fuzzy/" + pair + "\":" + flag(bit)) != std::string::npos);
            for (int i : {0, 1})
                CHECK((yaml.find(std::string("derive/^") + pair[i] + "/" + pair[1-i] + "/") != std::string::npos) == (on && bool(mask & bit)));
            bit *= 2;
        }
        CHECK(yaml.find("1.2") != std::string::npos);
        CHECK_EQ(slurp(custom), patch);
    }
    // 自定扣分后再切换 AI 模糊音增强（含“输入功能”页恢复默认把开关写回 false）不改回预设（#8）
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_ai/fuzzy_penalty":0})", &errors), SUZU_OK);
    for (auto on : {"true", "false"}) {
        CHECK_EQ(settings::write_json(dir.u8string(), std::string("{\"llm_rerank/unified/fp\":") + on + "}", &errors), SUZU_OK);
        CHECK(read_settings(dir).find("\"suzu_ai/fuzzy_penalty\":0") != std::string::npos);
    }
    // 备份同时指定开关与扣分时，显式数值优先。随后恢复输入功能默认也保留小数。
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"llm_rerank/unified/fp":true,"suzu_ai/fuzzy_penalty":1.5})", &errors), SUZU_OK);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"llm_rerank/unified/fp":false})", &errors), SUZU_OK);
    CHECK(read_settings(dir).find("\"suzu_ai/fuzzy_penalty\":1.5") != std::string::npos);
    // 扣分恰好为 2、开关关：仍读作关（旧版 fp==2 推断开关只用于没有 suzu_fuzzy/enabled 的旧文件）
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_ai/fuzzy_penalty":2})", &errors), SUZU_OK);
    CHECK(read_settings(dir).find("\"llm_rerank/unified/fp\":false") != std::string::npos);
    CHECK(slurp(file).find("speller/algebra/+") == std::string::npos);
}

// Android 用同一套字段与模糊音规则，只是覆盖值写 suzu_rank.yaml、生效值取 build/suzu.schema.yaml（#8）
void test_android_settings_profile() {
    g_case = "android_settings";
    auto dir = fresh_dir(g_case);
    const auto& p = settings::kAndroid;
    const auto file = dir / "suzu_rank.yaml";
    auto read = [&] {
        std::string j;
        CHECK_EQ(settings::read_json(dir.u8string(), &j, p), SUZU_OK);
        return j;
    };
    auto write = [&](const std::string & changes) {
        std::string errors;
        return settings::write_json(dir.u8string(), changes, &errors, p);
    };
    // 旧版 Kotlin 写的文件：键不加引号，开关只由 fp=2 表示
    spit(file, "# Suzu 排序参数，由设置页写入\npatch:\n  llm_rerank/unified/stick: 1.8\n  llm_rerank/typo: false\n"
               "  llm_rerank/unified/fp: 2\n  suzu_fuzzy/nl: true\n  speller/algebra/+:\n    - derive/^l/n/\n");
    fs::create_directories(dir / "build");
    spit(dir / "build" / "suzu.schema.yaml", "llm_rerank:\n  long_sentence_keep: 4\n");
    auto j = read();
    CHECK(j.find("\"llm_rerank/unified/stick\":1.8") != std::string::npos);
    CHECK(j.find("\"llm_rerank/typo\":false") != std::string::npos);
    CHECK(j.find("\"llm_rerank/unified/fp\":true") != std::string::npos);
    CHECK(j.find("\"suzu_ai/fuzzy_penalty\":2") != std::string::npos);
    CHECK(j.find("\"suzu_fuzzy/nl\":true") != std::string::npos);
    CHECK(j.find("\"llm_rerank/long_sentence_keep\":4") != std::string::npos);
    // 自定扣分后切换开关不改回预设，音对随开关进出拼写规则
    CHECK_EQ(write(R"({"suzu_ai/fuzzy_penalty":1.5})"), SUZU_OK);
    CHECK(slurp(file).find("derive/^n/l/") != std::string::npos);
    CHECK_EQ(write(R"({"llm_rerank/unified/fp":false})"), SUZU_OK);
    j = read();
    CHECK(j.find("\"suzu_ai/fuzzy_penalty\":1.5") != std::string::npos);
    CHECK(j.find("\"llm_rerank/unified/fp\":false") != std::string::npos);
    CHECK(slurp(file).find("speller/algebra/+") == std::string::npos);
    CHECK(j.find("\"llm_rerank/unified/stick\":1.8") != std::string::npos);
    CHECK_EQ(write(R"({"suzu_ai/fuzzy_penalty":3})"), SUZU_OK);
    CHECK_EQ(write(R"({"llm_rerank/unified/fp":true})"), SUZU_OK);
    CHECK(read().find("\"suzu_ai/fuzzy_penalty\":2") != std::string::npos);
    CHECK(slurp(file).find("derive/^l/n/") != std::string::npos);
    // 核心热更新读的键：fp 是实际扣分，开关另存
    CHECK(slurp(file).find("\"llm_rerank/unified/fp\": 2") != std::string::npos);
    CHECK(slurp(file).find("\"suzu_fuzzy/enabled\": true") != std::string::npos);
    // 不碰桌面端文件，也不建 suzu.custom.yaml
    CHECK(!fs::exists(dir / "suzu_settings.yaml"));
    CHECK(!fs::exists(dir / "suzu.custom.yaml"));
    CHECK(!fs::exists(dir / "rime_ice.custom.yaml"));
    CHECK_EQ(write(R"({"suzu_ai/fuzzy_penalty":11})"), SUZU_E_VALIDATION);
}

void test_settings_write() {
    g_case = "settings_write";
    fs::path dir = fresh_dir("settings_write");
    spit(dir / "rime_ice.custom.yaml", kCustom);
    std::string errors;

    CHECK_EQ(settings::write_json(dir.u8string(), R"({"llm_rerank/unified/top_gate": 2, "recent_boost_filter/idx": 3, "llm_rerank/stage2": false, "llm_rerank/unified/alpha": 0.1234567})", &errors),
             SUZU_OK);
    CHECK(errors.empty());
    CHECK_EQ(slurp(dir / "suzu_settings.yaml"),
             std::string("# 由 Suzu 设置页生成，请在设置页里修改。由 rime_ice.schema.yaml 的 __patch 在 rime_ice.custom 之后引用，优先于其中的同名设置。\n"
                         "patch:\n"
                         "  \"llm_rerank/unified/top_gate\": 2.0\n"
                         "  \"llm_rerank/unified/alpha\": 0.123457\n"
                         "  \"recent_boost_filter/idx\": 3\n"
                         "  \"llm_rerank/stage2\": false\n"));
    // 不再改动 rime_ice.custom.yaml（由方案 __patch 链直接引用 suzu_settings）
    CHECK_EQ(slurp(dir / "rime_ice.custom.yaml"), std::string(kCustom));
    CHECK(!fs::exists(dir / "rime_ice.custom.yaml.bak-before-settings"));

    // 再写：合并已有覆盖值，null 显式写回默认值（覆盖上次部署编进 build 的旧值），接入行不重复
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"recent_boost_filter/idx": null, "llm_rerank/max_candidates": 8})", &errors), SUZU_OK);
    std::string s = slurp(dir / "suzu_settings.yaml");
    CHECK(s.find("top_gate\": 2.0") != std::string::npos);
    CHECK(s.find("max_candidates\": 8") != std::string::npos);
    CHECK(s.find("\"recent_boost_filter/idx\": 2") != std::string::npos);
    CHECK_EQ(slurp(dir / "rime_ice.custom.yaml"), std::string(kCustom));
    std::string j = read_settings(dir);
    CHECK(j.find(R"("llm_rerank/max_candidates":8)") != std::string::npos);
    CHECK(j.find(R"("recent_boost_filter/idx":2)") != std::string::npos);

    // 快捷键字段读写、重置与非法值校验
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/drop_cand": "Control+Shift+D"})", &errors), SUZU_OK);
    CHECK(errors.empty());
    j = read_settings(dir);
    CHECK(j.find(R"("key_binder/drop_cand":"Control+Shift+D")") != std::string::npos);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/drop_cand": "BadMod+d"})", &errors), SUZU_E_VALIDATION);
    CHECK(!errors.empty());
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/drop_cand": null})", &errors), SUZU_OK);
    j = read_settings(dir);
    CHECK(j.find(R"("key_binder/drop_cand":"Control+d")") != std::string::npos);

    // 随时可按的开关键：必须带修饰键或是 F 键；与其他快捷键相同（含 Shift 键的两种写法）时拒绝
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/toggle_ascii_punct": "p"})", &errors), SUZU_E_VALIDATION);
    CHECK(errors.find("key_binder/toggle_ascii_punct") != std::string::npos);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/switcher": "F2"})", &errors), SUZU_OK);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/toggle_ai_rerank": "Control+Shift+numbersign"})", &errors),
             SUZU_E_VALIDATION);
    CHECK(errors.find("中英标点") != std::string::npos);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/pin_cand": "Control+d"})", &errors), SUZU_E_VALIDATION);
    // 先把中英标点改走，原来的键就能给别的项用
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/toggle_ascii_punct": "Control+Alt+p"})", &errors), SUZU_OK);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/toggle_ai_rerank": "Control+Shift+3"})", &errors), SUZU_OK);
    j = read_settings(dir);
    CHECK(j.find(R"("key_binder/toggle_ai_rerank":"Control+Shift+3")") != std::string::npos);
    CHECK_EQ(settings::write_json(dir.u8string(),
                                  R"({"key_binder/toggle_ascii_punct": null, "key_binder/toggle_ai_rerank": null, "key_binder/switcher": null})",
                                  &errors),
             SUZU_OK);

    // 删除学到的词可以改键；与固定按键（打字、选词、翻页、编辑键、系统切换输入法）相同时拒绝
    j = read_settings(dir);
    CHECK(j.find(R"("key_binder/delete_candidate":"Control+Delete")") != std::string::npos);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/delete_candidate": "Control+BackSpace"})", &errors),
             SUZU_E_VALIDATION);
    CHECK(errors.find("删除一个音节") != std::string::npos);
    for (const char * bad : {R"({"key_binder/drop_cand": "q"})", R"({"key_binder/drop_cand": "Shift+Q"})",
                             R"({"key_binder/drop_cand": "3"})", R"({"key_binder/drop_cand": "minus"})",
                             R"({"key_binder/drop_cand": "space"})", R"({"key_binder/toggle_ai_rerank": "Control+space"})",
                             R"({"key_binder/toggle_ai_rerank": "F4"})", R"({"key_binder/hide_cand": "Delete"})"}) {
        CHECK_EQ(settings::write_json(dir.u8string(), bad, &errors), SUZU_E_VALIDATION);
    }
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/pin_cand": "Control+Delete"})", &errors), SUZU_E_VALIDATION);
    CHECK(errors.find("删除学到的词") != std::string::npos);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/delete_candidate": "Control+k"})", &errors), SUZU_OK);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/switcher": "F4"})", &errors), SUZU_OK);   // 方案菜单本来就认 F4
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/delete_candidate": null, "key_binder/switcher": null})", &errors),
             SUZU_OK);
    // 方案菜单默认 Ctrl+Alt+`；Ctrl+` 与 Ctrl+Shift+` 让给应用，也能设给别的项
    j = read_settings(dir);
    CHECK(j.find(R"("key_binder/switcher":"Control+Alt+grave")") != std::string::npos);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/pin_cand": "Control+grave", "key_binder/hide_cand": "Control+Shift+grave"})",
                                  &errors),
             SUZU_OK);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"key_binder/pin_cand": null, "key_binder/hide_cand": null})", &errors), SUZU_OK);

    // 校验失败：全部报出，什么都不写
    const std::string before = slurp(dir / "suzu_settings.yaml");
    CHECK_EQ(settings::write_json(dir.u8string(),
                                  R"({"llm_rerank/unified/top_gate": 11, "llm_rerank/max_candidates": 3.5, "llm_rerank/stage2": 1,
                                      "recent_boost_filter/idx": "2", "bogus": 1, "llm_rerank/unified/fb": 1})",
                                  &errors),
             SUZU_E_VALIDATION);
    CHECK(errors.find(R"("llm_rerank/unified/top_gate":"首位门控 须在 0 到 10 之间")") != std::string::npos);
    CHECK(errors.find(R"("llm_rerank/max_candidates":"词语重排候选数 须为整数")") != std::string::npos);
    CHECK(errors.find(R"("llm_rerank/stage2":"长句嵌套推理 须为开或关")") != std::string::npos);
    CHECK(errors.find(R"("recent_boost_filter/idx":"提升到第几位 须为数字")") != std::string::npos);
    CHECK(errors.find(R"("bogus":"未知设置：bogus")") != std::string::npos);
    CHECK(errors.find("unified/fb") == std::string::npos);
    CHECK_EQ(slurp(dir / "suzu_settings.yaml"), before);

    CHECK_EQ(settings::write_json(dir.u8string(), "{not json", &errors), SUZU_E_INVALID_ARGUMENT);
    CHECK_EQ(settings::write_json((g_root / "no_such_dir").u8string(), "{}", &errors), SUZU_E_NOT_FOUND);
}

// 组合推理（Pleroma）的模型库与选择：清单解析、按 id 解析路径、校验、写出的补丁格式与读回
void test_pleroma() {
    g_case = "pleroma";
    fs::path ud = fresh_dir("pleroma 用户");
    std::string out, errors;
    // 没有模型库：返回空列表与原因，开不了
    CHECK_EQ(pleroma::library_json(ud.u8string(), &out), SUZU_OK);
    CHECK(out.find(R"("models":[])") != std::string::npos);
    CHECK(out.find(R"("error":"library_missing")") != std::string::npos);
    CHECK_EQ(pleroma::read_json(ud.u8string(), &out), SUZU_OK);
    CHECK(out.find(R"("enabled":false)") != std::string::npos);

    fs::create_directories(ud / "pleroma");
    spit(ud / "pleroma" / "a.gguf", "x");
    spit(ud / "pleroma" / "a.vocab.txt", "x");
    spit(ud / "pleroma" / "b.gguf", "x");
    spit(ud / "pleroma" / "shared.vocab.txt", "x");
    spit(ud / "pleroma" / "library.json", R"({
  "models": [
    {"id": "A", "title": "模型甲", "note": "通才", "file": "a.gguf", "vocab": "a.vocab.txt", "extra": {"x": [1, 2]}},
    {"id": "B", "title": "模型乙", "file": "b.gguf", "vocab": "shared.vocab.txt", "role": "expert"},
    {"id": "C", "title": "缺文件", "file": "c.gguf", "vocab": "shared.vocab.txt", "repo": "IzumiThe3rd/C", "revision": "abc", "sha256": "00ff", "size": 1234},
    {"id": "Bad", "file": "../escape.gguf", "vocab": "shared.vocab.txt"}
  ],
  "presets": [{"title": "甲乙", "name": "甲乙增强", "a": "A", "b": "B", "weight_a": 0.55},
              {"title": "乙甲", "a": "A", "b": "B", "weight_a": 0.3}]
})");
    CHECK_EQ(pleroma::library_json(ud.u8string(), &out), SUZU_OK);
    CHECK(out.find(R"("id":"A","title":"模型甲","note":"通才")") != std::string::npos);
    CHECK(out.find(R"({"title":"甲乙","name":"甲乙增强","a":"A")") != std::string::npos);
    CHECK(out.find(R"({"title":"乙甲","name":"乙甲","a":"A")") != std::string::npos);   // 没写 name 时用 title
    CHECK(out.find(R"("id":"C")") != std::string::npos);
    CHECK(out.find(R"("title":"模型乙","note":"","role":"expert")") != std::string::npos);
    CHECK(out.find(R"("note":"通才","role":"generalist")") != std::string::npos);
    CHECK(out.find(R"("available":false)") != std::string::npos);
    // 下载来源照 models.json 的字段透传；没写的留空
    CHECK(out.find(R"("repo":"IzumiThe3rd/C","revision":"abc","sha256":"00ff","size":1234,"vocab_remote":"c.gguf.vocab.txt")") != std::string::npos);
    CHECK(out.find(R"("repo":"","revision":"","sha256":"","size":0,"vocab_remote":"a.gguf.vocab.txt")") != std::string::npos);
    CHECK(out.find(R"("id":"C",)") != std::string::npos && out.find(R"("available":false,"owned":true)") != std::string::npos);
    CHECK(out.find(R"("available":true,"owned":true)") != std::string::npos);
    CHECK(out.find(R"("capabilities":["diff_attn"])") != std::string::npos);
    CHECK(out.find(R"("id":"Bad")") == std::string::npos);   // 带路径的文件名不收
    CHECK(out.find(R"("weight_a":0.55)") != std::string::npos);
    CHECK(out.find("error") == std::string::npos);

    // 写选择：按 id 解析成库目录里的路径
    CHECK_EQ(pleroma::write_json(ud.u8string(), R"({"enabled": true, "id_a": "A", "id_b": "B", "weight_a": 0.55})", &errors),
             SUZU_OK);
    const std::string y = slurp(ud / "suzu_pleroma.yaml");
    CHECK(y.find("patch:\n") != std::string::npos);
    CHECK(y.find(R"("pleroma/enabled": true)") != std::string::npos);
    CHECK(y.find(R"("pleroma/weight_a": 0.5500)") != std::string::npos);
    CHECK(y.find("\"pleroma/model_a\": \"" + (ud / "pleroma" / "a.gguf").generic_u8string() + "\"") != std::string::npos);
    CHECK(y.find("\"pleroma/vocab_b\": \"" + (ud / "pleroma" / "shared.vocab.txt").generic_u8string() + "\"") != std::string::npos);
    CHECK_EQ(pleroma::read_json(ud.u8string(), &out), SUZU_OK);
    CHECK(out.find(R"("enabled":true,"id_a":"A","id_b":"B","weight_a":0.55)") != std::string::npos);
    CHECK(out.find(R"("preset":"甲乙增强")") != std::string::npos);   // 与预设一致：给出语义名

    // 运行时忽略注释，资产管理也必须把这两个模型视为在用。
    spit(ud / "suzu_pleroma.yaml", y + "# \"pleroma/enabled\": false\n");
    CHECK_EQ(pleroma::read_json(ud.u8string(), &out), SUZU_OK);
    CHECK(out.find(R"("enabled":true,"id_a":"A","id_b":"B","weight_a":0.55)") != std::string::npos);
    CHECK(pleroma::references(ud.u8string(), (ud / "pleroma" / "a.gguf").u8string()));
    spit(ud / "suzu_pleroma.yaml", y);

    // 只改权重，其余保留；校验失败什么都不写
    CHECK_EQ(pleroma::write_json(ud.u8string(), R"({"weight_a": 0.2})", &errors), SUZU_OK);
    {
        std::string o2;
        CHECK_EQ(pleroma::read_json(ud.u8string(), &o2), SUZU_OK);
        CHECK(o2.find(R"("preset":"")") != std::string::npos);   // 自定义组合
    }
    // 实际要加载的模型由核心给出（Android 推理服务据此传参）
    CHECK_EQ(pleroma::read_json(ud.u8string(), &out), SUZU_OK);
    CHECK(out.find("\"load\":{\"fused\":true,\"model\":" + json::quote((ud / "pleroma" / "a.gguf").generic_u8string())) != std::string::npos);
    CHECK(out.find("\"vocab_b\":" + json::quote((ud / "pleroma" / "shared.vocab.txt").generic_u8string()) + ",\"weight_a\":0.2,\"schedule\":1}") !=
          std::string::npos);
    CHECK(slurp(ud / "suzu_pleroma.yaml").find(R"("pleroma/id_b": "B")") != std::string::npos);
    const std::string before = slurp(ud / "suzu_pleroma.yaml");
    CHECK_EQ(pleroma::write_json(ud.u8string(), R"({"weight_a": 1.5, "id_b": "C", "id_a": "nope", "x": 1})", &errors),
             SUZU_E_VALIDATION);
    CHECK(errors.find(R"("weight_a")") != std::string::npos);
    CHECK(errors.find(R"("id_b")") != std::string::npos);
    CHECK(errors.find(R"("id_a")") != std::string::npos);
    CHECK(errors.find(R"("x")") != std::string::npos);
    CHECK_EQ(slurp(ud / "suzu_pleroma.yaml"), before);

    // 输入法写的加载状态一并读回
    spit(ud / "suzu_pleroma_status.json", R"({"state":"ready","planned":"fused"})" "\n");
    CHECK_EQ(pleroma::read_json(ud.u8string(), &out), SUZU_OK);
    CHECK(out.find(R"("status":{"state":"ready","planned":"fused"})") != std::string::npos);

    // 单独使用模型库里的一个模型：组合的选择保留
    CHECK_EQ(pleroma::write_json(ud.u8string(), R"({"mode": "single", "id_single": "B"})", &errors), SUZU_OK);
    {
        const std::string ys = slurp(ud / "suzu_pleroma.yaml");
        CHECK(ys.find(R"("pleroma/mode": single)") != std::string::npos);
        CHECK(ys.find("\"pleroma/model_s\": \"" + (ud / "pleroma" / "b.gguf").generic_u8string() + "\"") != std::string::npos);
        CHECK(ys.find(R"("pleroma/id_a": "A")") != std::string::npos);
    }
    CHECK_EQ(pleroma::read_json(ud.u8string(), &out), SUZU_OK);
    CHECK(out.find(R"("mode":"single","id_single":"B")") != std::string::npos);
    CHECK(out.find("\"load\":{\"fused\":false,\"model\":" + json::quote((ud / "pleroma" / "b.gguf").generic_u8string()) + ",\"vocab\":") !=
          std::string::npos);
    CHECK_EQ(pleroma::write_json(ud.u8string(), R"({"mode": "both"})", &errors), SUZU_E_VALIDATION);
    CHECK_EQ(pleroma::write_json(ud.u8string(), R"({"id_single": ""})", &errors), SUZU_OK);
    CHECK(slurp(ud / "suzu_pleroma.yaml").find("pleroma/model_s") == std::string::npos);
    CHECK_EQ(pleroma::read_json(ud.u8string(), &out), SUZU_OK);
    CHECK(out.find(R"("load":null)") != std::string::npos);   // 单模型没选：不加载模型库里的模型
    CHECK_EQ(pleroma::read_json(ud.u8string(), &out), SUZU_OK);
    CHECK(out.find(R"("id_single":"")") != std::string::npos);
    CHECK_EQ(pleroma::write_json(ud.u8string(), R"({"mode": "fused"})", &errors), SUZU_OK);

    // 关闭
    CHECK_EQ(pleroma::write_json(ud.u8string(), R"({"enabled": false})", &errors), SUZU_OK);
    CHECK_EQ(pleroma::read_json(ud.u8string(), &out), SUZU_OK);
    CHECK(out.find(R"("enabled":false)") != std::string::npos);

    // 删除模型库里的模型：启用中的组合成员不删，关掉后删得掉；共用的词表留着，独占的一起删
    CHECK_EQ(pleroma::write_json(ud.u8string(), R"({"enabled": true, "mode": "fused", "id_a": "A", "id_b": "B"})", &errors),
             SUZU_OK);
    CHECK_EQ(pleroma::remove_json(ud.u8string(), "B", &errors), SUZU_E_VALIDATION);
    CHECK(errors.find("正在使用") != std::string::npos);
    CHECK(fs::exists(ud / "pleroma" / "b.gguf"));
    CHECK_EQ(pleroma::write_json(ud.u8string(), R"({"enabled": false})", &errors), SUZU_OK);
    CHECK_EQ(pleroma::remove_json(ud.u8string(), "B", &errors), SUZU_OK);
    CHECK(!fs::exists(ud / "pleroma" / "b.gguf"));
    CHECK(fs::exists(ud / "pleroma" / "shared.vocab.txt"));   // C 也用这份词表
    CHECK_EQ(pleroma::remove_json(ud.u8string(), "A", &errors), SUZU_OK);
    CHECK(!fs::exists(ud / "pleroma" / "a.gguf"));
    CHECK(!fs::exists(ud / "pleroma" / "a.vocab.txt"));
    CHECK(fs::exists(ud / "pleroma" / "library.json"));
    CHECK_EQ(pleroma::remove_json(ud.u8string(), "nope", &errors), SUZU_E_NOT_FOUND);
}

void test_pleroma_assets() {
    // 随包名录 + “模型”页下载目录里已有的同一文件：直接引用，不重复下载；删除互相检查引用
    g_case = "pleroma_assets";
    fs::path root = fresh_dir("pleroma 资产");
    fs::path ud = root / "用户", mdir = root / "models", share = root / "share";
    fs::create_directories(ud);
    fs::create_directories(mdir);
    fs::create_directories(share);
    // “模型”页已下载 PG200（模型 + <id>.vocab.txt）
    spit(mdir / "pg200.gguf", "PG200-WEIGHTS");
    spit(mdir / "PG200.vocab.txt", "pg-vocab\n");
    std::string pg_sha, pv_sha, out, errors;
    CHECK(models::sha256_file((mdir / "pg200.gguf").u8string(), &pg_sha));
    CHECK(models::sha256_file((mdir / "PG200.vocab.txt").u8string(), &pv_sha));
    spit(share / "models.json", R"({"schema":1,"models":[{"id":"PG200","title":"PG200","repo":"r","revision":"v","file":"pg200.gguf","sha256":")" +
                                    pg_sha + R"(","size":13}]})");
    spit(share / "pleroma.json", R"({"schema": 1,
  "models": [
    {"id": "pg200", "title": "Suzu-UER6-PG200", "note": "6 层通用模型", "file": "pg200.gguf", "vocab": "pg200.vocab.txt",
     "repo": "r", "revision": "v", "sha256": ")" + pg_sha + R"(", "size": 13, "vocab_sha256": ")" + pv_sha + R"(", "vocab_size": 9},
    {"id": "sophia", "title": "Suzu-Pleroma-Sophia", "note": "通用模型（日常口语）", "file": "sophia.gguf", "vocab": "p.vocab.txt", "vocab_remote": "p.vocab.txt",
     "repo": "r2", "revision": "v2", "sha256": "", "size": 5, "requires": ["diff_attn"]},
    {"id": "future", "title": "新架构", "file": "f.gguf", "vocab": "p.vocab.txt", "requires": ["diff_attn", "warp_drive"]}
  ],
  "presets": [{"id": "general", "name": "综合增强", "title": "综合增强：PG200 40% + Sophia 60%", "a": "pg200", "b": "sophia", "weight_a": 0.4},
              {"id": "nope", "name": "未来", "title": "未来", "a": "pg200", "b": "future", "weight_a": 0.5}]
})");
    const std::string cat = (share / "pleroma.json").u8string(), md = mdir.u8string();
    CHECK_EQ(pleroma::library_json(ud.u8string(), cat, md, &out), SUZU_OK);
    CHECK(out.find(R"("picker_title":"Suzu-UER6-PG200")") != std::string::npos);
    CHECK(out.find(R"("picker_title":"Sophia（通用模型）")") != std::string::npos);
    // PG200 引用“模型”页的文件，不属于模型库目录
    CHECK(out.find("\"model_path\":\"" + (mdir / "pg200.gguf").generic_u8string() + "\"") != std::string::npos);
    CHECK(out.find("\"vocab_path\":\"" + (mdir / "PG200.vocab.txt").generic_u8string() + "\"") != std::string::npos);
    CHECK(out.find(R"("available":true,"owned":false)") != std::string::npos);
    CHECK(out.find(R"("vocab_remote":"p.vocab.txt")") != std::string::npos);
    CHECK(out.find(R"("id":"future")") == std::string::npos);   // 本核心不支持的特性：不列出
    CHECK(out.find(R"("name":"综合增强","a":"pg200","b":"sophia","weight_a":0.4,"id":"general")") != std::string::npos);
    CHECK(out.find(R"("id":"nope")") == std::string::npos);     // 引用了不列出的模型的组合也去掉
    CHECK(fs::exists(ud / "pleroma" / ".asset_hashes"));          // 算过的哈希有缓存
    // 哈希不一致的文件不认
    spit(mdir / "other.gguf", "PG200-WEIGHTX");
    CHECK_EQ(pleroma::library_json(ud.u8string(), cat, md, &out), SUZU_OK);
    CHECK(out.find("other.gguf") == std::string::npos);

    // Sophia 下载到模型库目录后，组合 PG200（引用）+ Sophia（库目录）
    fs::create_directories(ud / "pleroma");
    spit(ud / "pleroma" / "sophia.gguf", "SOPHI");
    spit(ud / "pleroma" / "p.vocab.txt", "p\n");
    CHECK_EQ(pleroma::write_json(ud.u8string(), cat, md, R"({"enabled": true, "id_a": "pg200", "id_b": "sophia", "weight_a": 0.4})", &errors),
             SUZU_OK);
    const std::string y = slurp(ud / "suzu_pleroma.yaml");
    CHECK(y.find("\"pleroma/model_a\": \"" + (mdir / "pg200.gguf").generic_u8string() + "\"") != std::string::npos);
    CHECK(y.find("\"pleroma/model_b\": \"" + (ud / "pleroma" / "sophia.gguf").generic_u8string() + "\"") != std::string::npos);
    CHECK_EQ(pleroma::read_json(ud.u8string(), cat, md, &out), SUZU_OK);
    CHECK(out.find(R"("preset":"综合增强")") != std::string::npos);   // 按随包名录认出预设

    // “模型”页删 PG200：组合推理正在用，拒绝
    CHECK_EQ(models::remove((share / "models.json").u8string(), "PG200", md, ud.u8string(), &errors), SUZU_E_VALIDATION);
    CHECK(errors.find("组合推理") != std::string::npos);
    CHECK(fs::exists(mdir / "pg200.gguf"));
    // 组合推理这边也删不了引用来的文件（关掉组合后提示去“模型”页）
    CHECK_EQ(pleroma::write_json(ud.u8string(), cat, md, R"({"enabled": false})", &errors), SUZU_OK);
    CHECK_EQ(pleroma::remove_json(ud.u8string(), cat, md, "pg200", &errors), SUZU_E_VALIDATION);
    CHECK(errors.find("模型") != std::string::npos);
    // 组合关掉后“模型”页可以删
    CHECK_EQ(models::remove((share / "models.json").u8string(), "PG200", md, ud.u8string(), &errors), SUZU_OK);
    CHECK(!fs::exists(mdir / "pg200.gguf"));
    CHECK_EQ(pleroma::library_json(ud.u8string(), cat, md, &out), SUZU_OK);
    CHECK(out.find(R"("id":"pg200")") != std::string::npos);
    CHECK(out.find("\"model_path\":\"" + (ud / "pleroma" / "pg200.gguf").generic_u8string() + "\"") != std::string::npos);
    // 启用时选不了没下载的模型
    CHECK_EQ(pleroma::write_json(ud.u8string(), cat, md, R"({"id_a": "pg200"})", &errors), SUZU_E_VALIDATION);
    CHECK(errors.find("还没下载") != std::string::npos);

    // macOS 和 Android 缓存在子目录。Android 当前模型还可能放在用户目录。
    const fs::path mobile_root = ud / ".suzu-models";
    const std::string mobile_md = mobile_root.u8string();
    const fs::path managed = mobile_root / "pg200-revision";
    fs::create_directories(managed);
    spit(managed / "suzu.gguf", "PG200-WEIGHTS");
    spit(managed / "suzu.vocab.txt", "pg-vocab\n");
    const auto check_reused = [&](const fs::path & dir) {
        CHECK_EQ(pleroma::library_json(ud.u8string(), cat, mobile_md, &out), SUZU_OK);
        CHECK(out.find("\"model_path\":" + json::quote((dir / "suzu.gguf").generic_u8string())) != std::string::npos);
        CHECK(out.find(R"("available":true,"owned":false)") != std::string::npos);
        CHECK_EQ(pleroma::write_json(ud.u8string(), cat, mobile_md, R"({"enabled":true,"mode":"single","id_single":"pg200"})", &errors),
                 SUZU_OK);
        CHECK(pleroma::references(ud.u8string(), (dir / "suzu.gguf").u8string()));
        CHECK(pleroma::references(ud.u8string(), (dir / "suzu.vocab.txt").u8string()));
        CHECK_EQ(pleroma::write_json(ud.u8string(), cat, mobile_md, R"({"enabled":false})", &errors), SUZU_OK);
        CHECK(!pleroma::references(ud.u8string(), (dir / "suzu.gguf").u8string()));
    };
    check_reused(managed);
    fs::rename(managed, mobile_root / ".download-ignored");
    CHECK_EQ(pleroma::library_json(ud.u8string(), cat, mobile_md, &out), SUZU_OK);
    CHECK(out.find(".download-ignored") == std::string::npos);
    fs::rename(mobile_root / ".download-ignored" / "suzu.gguf", ud / "suzu.gguf");
    fs::rename(mobile_root / ".download-ignored" / "suzu.vocab.txt", ud / "suzu.vocab.txt");
    check_reused(ud);
}

void test_pleroma_asset_integrity() {
    // 库目录里的文件“存在”不等于“可启用”：权重大小、共享词表校验值不符时界面显示需下载，核心也拒绝启用；
    // 换回正确的文件后恢复。两边由同一个 resolve 判断，不会出现界面就绪而核心拒绝加载
    g_case = "pleroma_asset_integrity";
    fs::path root = fresh_dir("pleroma 完整性");
    fs::path ud = root / "用户", share = root / "share", lib = ud / "pleroma";
    fs::create_directories(lib);
    fs::create_directories(share);
    spit(lib / "a.gguf", "AAAA");
    spit(lib / "b.gguf", "BBBB");
    spit(lib / "s.vocab.txt", "ab\n");
    std::string a_sha, b_sha, v_sha, out, errors;
    CHECK(models::sha256_file((lib / "a.gguf").u8string(), &a_sha));
    CHECK(models::sha256_file((lib / "b.gguf").u8string(), &b_sha));
    CHECK(models::sha256_file((lib / "s.vocab.txt").u8string(), &v_sha));
    spit(share / "pleroma.json", R"({"schema": 1,
  "models": [
    {"id": "a", "title": "A", "file": "a.gguf", "vocab": "s.vocab.txt", "repo": "r", "revision": "v",
     "sha256": ")" + a_sha + R"(", "size": 4, "vocab_sha256": ")" + v_sha + R"(", "vocab_size": 3},
    {"id": "b", "title": "B", "file": "b.gguf", "vocab": "s.vocab.txt", "repo": "r", "revision": "v",
     "sha256": ")" + b_sha + R"(", "size": 4, "vocab_sha256": ")" + v_sha + R"(", "vocab_size": 3}
  ],
  "presets": [{"id": "ab", "name": "AB", "title": "AB", "a": "a", "b": "b", "weight_a": 0.5}]
})");
    const std::string cat = (share / "pleroma.json").u8string(), md = (root / "无").u8string();
    const auto available = [&](const char * id) {
        CHECK_EQ(pleroma::library_json(ud.u8string(), cat, md, &out), SUZU_OK);
        const auto at = out.find(std::string("{\"id\":\"") + id + "\"");
        if (at == std::string::npos) return false;
        const auto end = out.find('}', at);
        return out.substr(at, end - at).find(R"("available":true)") != std::string::npos;
    };
    const std::string enable = R"({"enabled": true, "id_a": "a", "id_b": "b", "weight_a": 0.5})";

    CHECK(available("a") && available("b"));
    CHECK_EQ(pleroma::write_json(ud.u8string(), cat, md, enable, &errors), SUZU_OK);
    CHECK_EQ(pleroma::write_json(ud.u8string(), cat, md, R"({"enabled": false})", &errors), SUZU_OK);

    // 权重写了一半（大小不符）：只影响这个模型
    spit(lib / "a.gguf", "AAA");
    CHECK(!available("a") && available("b"));
    CHECK_EQ(pleroma::write_json(ud.u8string(), cat, md, enable, &errors), SUZU_E_VALIDATION);
    CHECK(errors.find("还没下载") != std::string::npos);
    spit(lib / "a.gguf", "AAAA");
    CHECK(available("a"));

    // 共享词表同体积损坏：用它的两个模型都不可启用
    spit(lib / "s.vocab.txt", "xy\n");
    CHECK(!available("a") && !available("b"));
    CHECK_EQ(pleroma::write_json(ud.u8string(), cat, md, enable, &errors), SUZU_E_VALIDATION);
    // 安装器换上校验通过的词表后恢复（哈希缓存按修改时间失效）
    fs::remove(lib / "s.vocab.txt");
    spit(lib / "s.vocab.txt", "ab\n");
    CHECK(available("a") && available("b"));
    CHECK_EQ(pleroma::write_json(ud.u8string(), cat, md, enable, &errors), SUZU_OK);
    CHECK_EQ(pleroma::read_json(ud.u8string(), cat, md, &out), SUZU_OK);
    CHECK(out.find(R"("fused":true)") != std::string::npos);

    // 已启用后词表缺失：读出的加载计划不再给出组合，界面同样显示需下载
    fs::remove(lib / "s.vocab.txt");
    CHECK(!available("a"));
    CHECK_EQ(pleroma::read_json(ud.u8string(), cat, md, &out), SUZU_OK);
    CHECK(out.find(R"("fused":true)") == std::string::npos);
}

void test_pleroma_load_check() {
    // 已启用的组合在加载前按保存时记下的大小与校验值核对文件：词表被同体积的坏文件替换后，
    // 读出的加载计划（Android 推理服务的启动参数）与输入法进程的加载检查都拒绝，换回正确的词表后恢复，保存的选择一直在
    g_case = "pleroma_load_check";
    fs::path root = fresh_dir("pleroma 加载校验");
    fs::path ud = root / "用户", share = root / "share", lib = ud / "pleroma";
    fs::create_directories(lib);
    fs::create_directories(share);
    spit(lib / "a.gguf", "AAAA");
    spit(lib / "b.gguf", "BBBB");
    spit(lib / "s.vocab.txt", "ab\n");
    std::string a_sha, b_sha, v_sha, out, errors;
    CHECK(models::sha256_file((lib / "a.gguf").u8string(), &a_sha));
    CHECK(models::sha256_file((lib / "b.gguf").u8string(), &b_sha));
    CHECK(models::sha256_file((lib / "s.vocab.txt").u8string(), &v_sha));
    spit(share / "pleroma.json", R"({"schema": 1,
  "models": [
    {"id": "a", "title": "A", "file": "a.gguf", "vocab": "s.vocab.txt", "repo": "r", "revision": "v",
     "sha256": ")" + a_sha + R"(", "size": 4, "vocab_sha256": ")" + v_sha + R"(", "vocab_size": 3},
    {"id": "b", "title": "B", "file": "b.gguf", "vocab": "s.vocab.txt", "repo": "r", "revision": "v",
     "sha256": ")" + b_sha + R"(", "size": 4, "vocab_sha256": ")" + v_sha + R"(", "vocab_size": 3}
  ]
})");
    const std::string cat = (share / "pleroma.json").u8string(), md = (root / "无").u8string();
    // 输入法进程里没有名录：只凭用户目录判断（与 read_json 单参数版、运行时的加载检查相同）
    const auto planned = [&](bool with_catalog) {
        if (with_catalog) CHECK_EQ(pleroma::read_json(ud.u8string(), cat, md, &out), SUZU_OK);
        else CHECK_EQ(pleroma::read_json(ud.u8string(), &out), SUZU_OK);
        return out.find(R"("load":{"fused":true)") != std::string::npos;
    };
    const auto selection_kept = [&] {
        CHECK_EQ(pleroma::read_json(ud.u8string(), &out), SUZU_OK);
        return out.find(R"("enabled":true,"id_a":"a","id_b":"b")") != std::string::npos;
    };
    CHECK_EQ(pleroma::write_json(ud.u8string(), cat, md, R"({"enabled": true, "id_a": "a", "id_b": "b", "weight_a": 0.5})",
                                 &errors), SUZU_OK);
    CHECK(planned(true) && planned(false));
    CHECK(pleroma::load_ready(ud.u8string()));
    const auto enabled_snapshot =
        suzu::logic::RuntimeOverrides::parse_patch_yaml(slurp(ud / "suzu_pleroma.yaml"));

    // 词表换成同体积的坏文件：文件还在、大小也对，但不能加载
    spit(lib / "s.vocab.txt", "xy\n");
    CHECK(!planned(true));
    CHECK(!planned(false));
    CHECK(!pleroma::load_ready(ud.u8string()));
    CHECK(!pleroma::load_ready(ud.u8string(), enabled_snapshot));
    CHECK(selection_kept());

    // 换回正确的词表：恢复，不用重新选择
    fs::remove(lib / "s.vocab.txt");
    spit(lib / "s.vocab.txt", "ab\n");
    CHECK(planned(true) && planned(false));
    CHECK(pleroma::load_ready(ud.u8string()));
    CHECK(selection_kept());

    // 权重写了一半（大小不符）同样拒绝
    spit(lib / "b.gguf", "BBB");
    CHECK(!planned(false));
    CHECK(!pleroma::load_ready(ud.u8string()));
    spit(lib / "b.gguf", "BBBB");
    CHECK(pleroma::load_ready(ud.u8string()));

    // 关闭后没有加载计划，加载检查也不放行
    CHECK_EQ(pleroma::write_json(ud.u8string(), cat, md, R"({"enabled": false})", &errors), SUZU_OK);
    CHECK(!planned(false));
    CHECK(!pleroma::load_ready(ud.u8string()));
    // 磁盘上的选择已变化，运行时检查仍应按传入的快照判断。
    CHECK(pleroma::load_ready(ud.u8string(), enabled_snapshot));

    // 旧版选择有名录时立即校验；读取不写选择文件，显式保存后无名录也能校验。
    const std::string a = (lib / "a.gguf").generic_u8string(), b = (lib / "b.gguf").generic_u8string(),
                      v = (lib / "s.vocab.txt").generic_u8string();
    spit(ud / "suzu_pleroma.yaml", "patch:\n  \"pleroma/enabled\": true\n  \"pleroma/id_a\": \"a\"\n  \"pleroma/id_b\": \"b\"\n"
                                   "  \"pleroma/model_a\": \"" + a + "\"\n  \"pleroma/vocab_a\": \"" + v + "\"\n"
                                   "  \"pleroma/model_b\": \"" + b + "\"\n  \"pleroma/vocab_b\": \"" + v + "\"\n");
    spit(lib / "s.vocab.txt", "xy\n");
    CHECK(planned(false));
    CHECK(!planned(true));
    CHECK(planned(false));
    CHECK(pleroma::load_ready(ud.u8string()));
    CHECK_EQ(pleroma::write_json(ud.u8string(), cat, md, R"({"weight_a": 0.6})", &errors), SUZU_OK);
    CHECK(!planned(false));
    CHECK(!pleroma::load_ready(ud.u8string()));
    CHECK(selection_kept());
    fs::remove(lib / "s.vocab.txt");
    spit(lib / "s.vocab.txt", "ab\n");
    CHECK(planned(false) && pleroma::load_ready(ud.u8string()));
}

void test_settings_hook() {
    // 旧版接入行嵌套在 patch 里，会让 llm_rerank 等只剩设置页改过的键：写入设置或 migrate 时删掉
    g_case = "settings_hook";
    std::string errors;
    {
        // 没有 custom.yaml：不新建
        fs::path dir = fresh_dir("hook_new");
        CHECK_EQ(settings::write_json(dir.u8string(), R"({"llm_rerank/unified/fb": 2})", &errors), SUZU_OK);
        CHECK(!fs::exists(dir / "rime_ice.custom.yaml"));
        CHECK(!settings::migrate(dir.u8string()));
    }
    {
        // 旧版设置页整份创建的文件：删除
        fs::path dir = fresh_dir("hook_created");
        spit(dir / "rime_ice.custom.yaml", "# 由 Suzu 设置页创建\npatch:\n  __patch: suzu_settings:/patch?\n");
        CHECK(settings::migrate(dir.u8string()));
        CHECK(!fs::exists(dir / "rime_ice.custom.yaml"));
        CHECK(!settings::migrate(dir.u8string()));
    }
    {
        // 旧版追加在手写文件末尾：删掉接入行、注释和多加的空行，其余原样，备份一次
        fs::path dir = fresh_dir("hook_appended");
        const std::string text = "# 注释\npatch:\n    foo: 1";
        spit(dir / "rime_ice.custom.yaml",
             text + "\n\n    # Suzu 设置页的覆盖值（suzu_settings.yaml），文件不存在时不影响部署\n    __patch: suzu_settings:/patch?\n");
        CHECK_EQ(settings::write_json(dir.u8string(), R"({"llm_rerank/unified/fb": 2})", &errors), SUZU_OK);
        CHECK_EQ(slurp(dir / "rime_ice.custom.yaml"), text + "\n");
        CHECK(slurp(dir / "rime_ice.custom.yaml.bak-before-settings").find("__patch: suzu_settings") != std::string::npos);
        CHECK(!settings::migrate(dir.u8string()));
    }
    {
        // 手动加的（缩进 4、不带问号）也删
        fs::path dir = fresh_dir("hook_manual");
        spit(dir / "rime_ice.custom.yaml", "patch:\n    foo: 1\n    __patch: suzu_settings:/patch\n    bar: 2\n");
        CHECK(settings::migrate(dir.u8string()));
        CHECK_EQ(slurp(dir / "rime_ice.custom.yaml"), std::string("patch:\n    foo: 1\n    bar: 2\n"));
    }
    {
        // 没有接入行：不动
        fs::path dir = fresh_dir("hook_none");
        const std::string text = "patch:\n  __patch: [a, b]\n  foo: 1\n";
        spit(dir / "rime_ice.custom.yaml", text);
        CHECK(!settings::migrate(dir.u8string()));
        CHECK_EQ(slurp(dir / "rime_ice.custom.yaml"), text);
    }
}

}  // namespace

// 候选生成的词典文件：附加词库只读 enabled.txt 启用的 <id>.dict.yaml，不读 .ref.yaml 原稿
void test_lexicon_sources() {
    g_case = "lexicon_sources";
    const fs::path root = g_root / "lexicon";
    fs::remove_all(root);
    const fs::path cn = root / "cn_dicts", add = root / "suzu_addons";
    fs::create_directories(cn);
    const std::string lex = cn.u8string();
    auto addon_names = [&] {
        std::vector<std::string> out;
        for (const std::string & f : suzu::lexicon_source_files(lex)) {
            fs::path p = fs::u8path(f);
            if (p.parent_path().filename() == "suzu_addons") out.push_back(p.filename().u8string());
        }
        std::string s;
        for (const auto & n : out) s += (s.empty() ? "" : "|") + n;
        return s;
    };
    // 固定三份，没有 extra 时不列
    CHECK_EQ(suzu::lexicon_source_files(lex).size(), (size_t)3);
    spit(cn / "extra.dict.yaml", "x");
    CHECK_EQ(suzu::lexicon_source_files(lex).size(), (size_t)4);
    // 没有附加词库目录
    CHECK_EQ(addon_names(), std::string());

    fs::create_directories(add);
    spit(add / "moegirl.dict.yaml", "x");
    spit(add / "moegirl.ref.yaml", "x");
    spit(add / "colloquial.dict.yaml", "x");
    spit(add / "colloquial.ref.yaml", "x");
    spit(add / "notes.yaml", "x");
    spit(add / "Bad.dict.yaml", "x");
    spit(add / "moegirl.scale.tmp", "x");
    // 没有 enabled.txt：旧版语义，所有合法 <id>.dict.yaml 都算启用；原稿和别的文件不读
    CHECK_EQ(addon_names(), std::string("colloquial.dict.yaml|moegirl.dict.yaml"));
    // 只启用一个
    spit(add / "enabled.txt", "moegirl\n");
    CHECK_EQ(addon_names(), std::string("moegirl.dict.yaml"));
    // 全部禁用：空清单
    spit(add / "enabled.txt", "");
    CHECK_EQ(addon_names(), std::string());
    // 清单里的 id 没有文件、不合法、重复、带空白与 CRLF
    spit(add / "enabled.txt", "colloquial\r\n missing \nmoegirl\n../etc\nBad\nmoegirl\n");
    CHECK_EQ(addon_names(), std::string("colloquial.dict.yaml|moegirl.dict.yaml"));
    // 启用的 id 只剩原稿：不读原稿
    fs::remove(add / "colloquial.dict.yaml");
    CHECK_EQ(addon_names(), std::string("moegirl.dict.yaml"));
    CHECK(suzu::lexicon_sources(lex).addon_list == suzu::AddonListState::Read);
    // 清单是目录（读不出）：一个都不读，也不回退成全部启用
    fs::remove(add / "enabled.txt");
    fs::create_directories(add / "enabled.txt");
    CHECK_EQ(addon_names(), std::string());
    CHECK(suzu::lexicon_sources(lex).addon_list == suzu::AddonListState::Unreadable);
    fs::remove_all(add / "enabled.txt");
    CHECK(suzu::lexicon_sources(lex).addon_list == suzu::AddonListState::Missing);

    // 用户目录单独传入：附加词库从用户目录找，不从内置词库目录推导
    const fs::path shared = g_root / "lexicon-shared" / "cn_dicts";
    fs::remove_all(shared.parent_path());
    fs::create_directories(shared);
    fs::create_directories(shared.parent_path() / "suzu_addons");
    spit(shared.parent_path() / "suzu_addons" / "bundled.dict.yaml", "x");   // 应用包里的同名目录不读
    auto user_names = [&](const std::string & user) {
        std::string s;
        for (const std::string & f : suzu::lexicon_source_files(shared.u8string(), user)) {
            fs::path p = fs::u8path(f);
            if (p.parent_path() == shared) continue;
            s += (s.empty() ? "" : "|") + p.filename().u8string();
        }
        return s;
    };
    spit(add / "enabled.txt", "moegirl\n");
    CHECK_EQ(user_names(root.u8string()), std::string("moegirl.dict.yaml"));
    // 用户导入词库：只读 active.txt 指向、且存在的合并词库；名字不合法不读
    fs::create_directories(root / "suzu_dicts");
    spit(root / "suzu_dicts" / "active.txt", "gen=3\npack=suzu_ud_3\n");
    CHECK_EQ(user_names(root.u8string()), std::string("moegirl.dict.yaml"));
    spit(root / "suzu_ud_3.dict.yaml", "x");
    spit(root / "suzu_ud_2.dict.yaml", "x");
    CHECK_EQ(user_names(root.u8string()), std::string("moegirl.dict.yaml|suzu_ud_3.dict.yaml"));
    CHECK_EQ(suzu::active_user_dict_pack(root.u8string()), std::string("suzu_ud_3"));
    spit(root / "suzu_dicts" / "active.txt", "pack=../etc\n");
    CHECK_EQ(user_names(root.u8string()), std::string("moegirl.dict.yaml"));
}

// ---------------------------------------------------------------- 用户导入词库

namespace {

std::string u16le(const std::string & utf8) {
    std::string o;
    for (uint32_t cp : [&] {
             std::vector<uint32_t> v;
             size_t i = 0;
             while (i < utf8.size()) {
                 unsigned char c = (unsigned char)utf8[i];
                 int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
                 uint32_t x = n == 1 ? c : n == 2 ? (c & 0x1f) : n == 3 ? (c & 0x0f) : (c & 0x07);
                 for (int k = 1; k < n; k++) x = (x << 6) | ((unsigned char)utf8[i + k] & 0x3f);
                 v.push_back(x);
                 i += n;
             }
             return v;
         }()) {
        o += (char)(cp & 0xff);
        o += (char)((cp >> 8) & 0xff);
    }
    return o;
}

void put16(std::string & b, size_t at, uint16_t v) {
    if (b.size() < at + 2) b.resize(at + 2, '\0');
    b[at] = (char)(v & 0xff);
    b[at + 1] = (char)(v >> 8);
}

// 最小的搜狗细胞词库：两个拼音、一个词“星宫”（词频 7）
std::string make_scel() {
    std::string b(0x2628, '\0');
    const unsigned char magic[12] = {0x40, 0x15, 0, 0, 0x44, 0x43, 0x53, 0x01, 0x01, 0, 0, 0};
    for (int i = 0; i < 12; i++) b[i] = (char)magic[i];
    std::string title = u16le("测试词库");
    b.replace(0x130, title.size(), title);
    size_t pos = 0x1540 + 4;
    const char * py[] = {"xing", "gong"};
    for (uint16_t i = 0; i < 2; i++) {
        std::string s = u16le(py[i]);
        put16(b, pos, i);
        put16(b, pos + 2, (uint16_t)s.size());
        b.replace(pos + 4, s.size(), s);
        pos += 4 + s.size();
    }
    std::string w = u16le("星宫");
    size_t p = 0x2628;
    put16(b, p, 1);
    put16(b, p + 2, 4);
    put16(b, p + 4, 0);
    put16(b, p + 6, 1);
    put16(b, p + 8, (uint16_t)w.size());
    b += w;
    put16(b, b.size(), 10);
    put16(b, b.size(), 7);
    b += std::string(8, '\0');
    return b;
}

std::string kv_value(const fs::path & p, const std::string & key) {
    std::istringstream in(slurp(p));
    std::string line;
    while (std::getline(in, line))
        if (line.rfind(key + "=", 0) == 0) return line.substr(key.size() + 1);
    return "";
}

bool has_line(const std::string & text, const std::string & line) {
    return ("\n" + text).find("\n" + line + "\n") != std::string::npos;
}

}  // namespace

void test_user_dicts() {
    g_case = "user_dicts";
    auto is_file = [](const fs::path & p) { return fs::is_regular_file(p); };
    using namespace suzu::input::dicts;
    // 读音规范化
    CHECK_EQ(normalize_reading("Xing'Gong"), std::string("xing gong"));
    CHECK_EQ(normalize_reading("lü  nu:"), std::string("lv nv"));
    CHECK_EQ(normalize_reading("ni3 hao"), std::string());
    // TXT 三种写法、UTF-16 带 BOM、坏行
    {
        auto r = parse_bytes("你好\n世界\tshi jie\n测试\tce shi\t12\n坏\t行\t多\t列\n\n# 注释\n", "a.txt");
        CHECK_EQ(r.format, std::string("txt"));
        CHECK_EQ(r.entries.size(), (size_t)3);
        CHECK_EQ(r.bad_lines, (int64_t)1);
        CHECK(r.entries[0].reading.empty() && r.entries[1].reading == "shi jie" && r.entries[2].weight == 12);
        std::string u16 = "\xff\xfe" + u16le("你好\tni hao\n");
        auto r2 = parse_bytes(u16, "b.txt");
        CHECK(r2.error.empty() && r2.entries.size() == 1 && r2.entries[0].reading == "ni hao");
        auto r3 = parse_bytes(std::string("\xc4\xe3\xba\xc3\n"), "gbk.txt");   // GBK 不支持
        CHECK_EQ(r3.error, std::string("unsupported_encoding"));
        auto r4 = parse_bytes(std::string("\xc4\xe3\xba\xc3\n\xca\xc0\xbd\xe7\n"), "gbk2.txt");   // 偶数字节也不当成无 BOM 的 UTF-16
        CHECK_EQ(r4.error, std::string("unsupported_encoding"));
    }
    // Rime YAML：只读正文与列序，不认 import_tables
    {
        auto r = parse_bytes("---\nname: x\nimport_tables:\n  - /etc/passwd\ncolumns:\n  - code\n  - text\n...\nxing gong\t星宫\n", "x.dict.yaml");
        CHECK_EQ(r.format, std::string("rime_yaml"));
        CHECK(r.entries.size() == 1 && r.entries[0].word == "星宫" && r.entries[0].reading == "xing gong");
        auto r2 = parse_bytes("---\nname: x\ncolumns: [text, weight]\n...\n星宫\t9\n", "y.txt");   // 内容像 Rime 词典
        CHECK(r2.format == "rime_yaml" && r2.entries.size() == 1 && r2.entries[0].weight == 9 && r2.entries[0].reading.empty());
    }
    // SCEL
    {
        auto r = parse_bytes(make_scel(), "c.scel");
        CHECK(r.error.empty());
        CHECK_EQ(r.title, std::string("测试词库"));
        CHECK(r.entries.size() == 1 && r.entries[0].word == "星宫" && r.entries[0].reading == "xing gong" && r.entries[0].weight == 7);
        std::string bad = make_scel();
        bad[5] = 0;
        CHECK_EQ(parse_bytes(bad, "d.scel").error, std::string("scel_bad_header"));
    }

    // 原权重换算（安卓换用别的词库包时）：端点外取端点值，节点之间按 ln(1+w) 插值，非法节点表不换算
    {
        set_source_weight_map({{0, 100}, {10, 200}, {100, 1000}});
        CHECK_EQ(scale_source_weight(0), (int64_t)100);
        CHECK_EQ(scale_source_weight(10), (int64_t)200);
        CHECK_EQ(scale_source_weight(5000), (int64_t)1000);
        const int64_t mid = scale_source_weight(30);
        CHECK(mid > 200 && mid < 1000);
        set_source_weight_map({{0, 0.2}, {10, 0.4}});
        CHECK_EQ(scale_source_weight(10), (int64_t)1);   // 正数不舍入成 0
        set_source_weight_map({{10, 100}, {5, 200}});   // 不递增：忽略
        CHECK_EQ(scale_source_weight(30), (int64_t)30);
        set_source_weight_map({});
        CHECK_EQ(scale_source_weight(30), (int64_t)30);
    }

    // 一个最小的主词库（内置目录）和用户目录
    const fs::path shared = g_root / "ud-shared", user = g_root / "ud-user";
    fs::remove_all(shared);
    fs::remove_all(user);
    fs::create_directories(shared / "cn_dicts");
    fs::create_directories(user);
    spit(shared / "rime_ice.dict.yaml", "---\nname: rime_ice\nimport_tables:\n  - cn_dicts/8105\n  - cn_dicts/base\n...\n");
    spit(shared / "cn_dicts" / "8105.dict.yaml",
         "---\nname: 8105\n...\n星\txing\t100\n宫\tgong\t100\n荔\tli\t50\n枝\tzhi\t50\n行\txing\t80\n行\thang\t70\n"
         "银\tyin\t100\n夜\tye\t100\n守\tshou\t100\n喵\tmiao\t10\n页\tye\t60\n首\tshou\t60\n");
    spit(shared / "cn_dicts" / "base.dict.yaml",
         "---\nname: base\n...\n星宫\txing gong\t5\n荔枝\tli zhi\t50\n夜守\tye shou\t1\n页首\tye shou\t8\n"
         "银行\tyin hang\t100\n行业\thang ye\t90\n你好\tni hao\t200\n");
    const std::string U = user.u8string(), S = shared.u8string();
    const fs::path src = g_root / "import.txt";
    std::string long_word = "星宫荔枝星宫荔枝星宫";   // 10 字：Rime 照收，AI 路径标记限制
    spit(src, "星宫荔枝\n夜守\tye shou\n银行\tyin xing\n行星\n喵喵喵\nHello世界\n星\txing\n" + long_word + "\n夜守\tye shuo\n");
    std::string out;
    CHECK(preview(U, S, src.u8string(), &out) == SUZU_OK);
    std::vector<std::pair<std::string, suzu::input::json::Value>> top;
    std::string perr;
    // 报告是嵌套 JSON，这里只取 token
    auto tk = out.find("\"token\":\"");
    CHECK(tk != std::string::npos);
    std::string token = out.substr(tk + 9, out.find('"', tk + 9) - tk - 9);
    CHECK(out.find("\"supplement\":50") != std::string::npos && out.find("\"common\":100") != std::string::npos);
    // 读音来源：文件、整词、切分、单字（多音字算低置信度）、补不出
    std::string staged = slurp(user / "suzu_dicts" / "staging" / token / "entries.tsv");
    CHECK(has_line(staged, "星宫荔枝\txing gong li zhi\t\tsegment\thigh\tai_length"));
    CHECK(has_line(staged, "夜守\tye shou\t\tfile\thigh\t"));
    CHECK(has_line(staged, "银行\tyin xing\t\tfile\thigh\t"));
    CHECK(has_line(staged, "行星\txing xing\t\tchar\tlow\t"));
    CHECK(has_line(staged, "喵喵喵\tmiao miao miao\t\tchar\thigh\t"));
    CHECK(has_line(staged, "Hello世界\t\t\tnone\thigh\tno_reading,ai_length"));
    CHECK(has_line(staged, "星\txing\t\tfile\thigh\tai_length"));
    CHECK(staged.find(long_word + "\t") != std::string::npos);
    // 文件给的读音不合法（shuo 不在主词库音节表里？在 8105 里没有 shuo）：改用整词读音并标记
    CHECK(has_line(staged, "夜守\tye shou\t\tword\thigh\tbad_file_reading") ||
          staged.find("夜守\tye shuo") == std::string::npos);
    // 修正低置信度读音：新读音必须合法
    CHECK(set_reading(U, S, "staging/" + token, "行星", "xing xing", "hang xing", &out) == SUZU_OK);
    CHECK(set_reading(U, S, "staging/" + token, "行星", "hang xing", "hang xin", &out) == SUZU_E_VALIDATION);
    CHECK(entries(U, "staging/" + token, "low", "", 0, 50, &out) == SUZU_OK && out.find("\"matched\":0") != std::string::npos);
    CHECK(entries(U, "staging/../x", "all", "", 0, 50, &out) == SUZU_E_INVALID_ARGUMENT);

    // 一条读音都补不出来：预览直接报没有词条
    spit(g_root / "noread.txt", "Hello\nabc\n");
    CHECK(preview(U, S, (g_root / "noread.txt").u8string(), &out) == SUZU_E_VALIDATION && out.find("no_entries") != std::string::npos);

    // 确认导入（补充）：同词同码不进合并词库，同词不同读音保留；权重取主词库多字词中位数
    CHECK(commit(U, S, token, "{\"name\":\"测试\",\"mode\":\"supplement\"}", &out) == SUZU_OK);
    const fs::path R = user / "suzu_dicts";
    std::string next = slurp(R / "next.dict.yaml");
    CHECK(has_line(next, "星宫荔枝\txing gong li zhi\t50"));
    CHECK(has_line(next, "银行\tyin xing\t50"));
    CHECK(has_line(next, "行星\thang xing\t50"));
    CHECK(has_line(next, "喵喵喵\tmiao miao miao\t50"));
    CHECK(has_line(next, long_word + "\txing gong li zhi xing gong li zhi xing gong\t50"));
    CHECK(next.find("夜守\tye shou") == std::string::npos);
    CHECK(next.find("星\txing\t") == std::string::npos);
    CHECK(next.find("Hello") == std::string::npos);
    const std::string sig1 = kv_value(R / "next.txt", "signature");
    CHECK(!sig1.empty());
    // 只有外部导入时：外部条数等于合并总数
    CHECK(!kv_value(R / "next.txt", "user_entries").empty());
    CHECK_EQ(kv_value(R / "next.txt", "user_entries"), kv_value(R / "next.txt", "entries"));
    std::string id1;
    {
        auto p = out.find("\"id\":\"");
        id1 = out.substr(p + 6, out.find('"', p + 6) - p - 6);
    }

    // 第二个词库（常用）：可以提高已有词；重复条目权重取大、不累加
    spit(g_root / "import2.dict.yaml", "---\nname: x\n...\n夜守\tye shou\t3\n银行\tyin xing\n");
    CHECK(preview(U, S, (g_root / "import2.dict.yaml").u8string(), &out) == SUZU_OK);
    tk = out.find("\"token\":\"");
    std::string token2 = out.substr(tk + 9, out.find('"', tk + 9) - tk - 9);
    CHECK(commit(U, S, token2, "{\"mode\":\"common\"}", &out) == SUZU_OK);
    std::string id2;
    {
        auto p = out.find("\"id\":\"");
        id2 = out.substr(p + 6, out.find('"', p + 6) - p - 6);
    }
    next = slurp(R / "next.dict.yaml");
    CHECK(has_line(next, "夜守\tye shou\t100"));
    CHECK(has_line(next, "银行\tyin xing\t100"));
    CHECK_EQ(kv_value(R / "next.txt", "shared"), std::string("1"));
    // 停用第一个：第二个提供的同一条还在
    CHECK(update(U, S, id1, "{\"enabled\":false}", &out) == SUZU_OK);
    next = slurp(R / "next.dict.yaml");
    CHECK(has_line(next, "银行\tyin xing\t100"));
    CHECK(next.find("星宫荔枝") == std::string::npos);
    CHECK(update(U, S, id1, "{\"enabled\":true}", &out) == SUZU_OK);

    // 输入法侧：装上 → 产物不对 → 回滚；同一份不反复重试；用户改动后再试
    Pending p;
    CHECK(install_next(U, &p));
    CHECK(p.gen == 1 && p.pack == "suzu_ud_1" && p.prev_pack.empty() && !p.samples.empty());
    CHECK(is_file(user / "suzu_ud_1.dict.yaml"));
    CHECK(slurp(user / "suzu_ud_1.dict.yaml").find("\nname: suzu_ud_1\n") != std::string::npos);
    CHECK(slurp(user / "suzu_dicts.yaml").find("[suzu_ud_1]") != std::string::npos);
    CHECK(!install_next(U, &p));   // 已有 pending
    std::string why;
    CHECK(!check_artifact(U, p, &why) && why == "table_missing");
    CHECK(rollback_pending(U, why));
    CHECK(!is_file(user / "suzu_ud_1.dict.yaml"));
    CHECK(slurp(user / "suzu_dicts.yaml").find("[]") != std::string::npos);
    CHECK_EQ(kv_value(R / "status.txt", "state"), std::string("failed"));
    CHECK(!install_next(U, &p));   // 这份失败过
    CHECK(is_file(R / "failed.txt"));
    forget_failure(U);             // 应用升级：同一份可以再试
    CHECK(!is_file(R / "failed.txt"));
    CHECK(update(U, S, id1, "{\"name\":\"改名\"}", &out) == SUZU_OK);   // 用户改动
    CHECK(install_next(U, &p));
    CHECK_EQ(p.gen, (int64_t)2);
    // 产物齐了（本次构建、表头正确）→ 切换
    fs::create_directories(user / "build");
    spit(user / "build" / "suzu_ud_2.table.bin", std::string("Rime::Table/4.0") + std::string(100, '\0'));
    CHECK(check_artifact(U, p, &why));
    commit_pending(U);
    CHECK_EQ(kv_value(R / "active.txt", "pack"), std::string("suzu_ud_2"));
    CHECK_EQ(kv_value(R / "active.txt", "user_entries"), kv_value(R / "active.txt", "entries"));
    CHECK_EQ(suzu::active_user_dict_pack(U), std::string("suzu_ud_2"));
    CHECK(!install_next(U, &p));   // 没变化
    // 表头不对也算失败
    CHECK(update(U, S, id2, "{\"enabled\":false}", &out) == SUZU_OK);
    CHECK(install_next(U, &p));
    CHECK(p.pack == "suzu_ud_3" && p.prev_pack == "suzu_ud_2");
    spit(user / "build" / "suzu_ud_3.table.bin", std::string(100, 'x'));
    CHECK(!check_artifact(U, p, &why) && why == "table_bad_header");
    CHECK(rollback_pending(U, why));
    CHECK(slurp(user / "suzu_dicts.yaml").find("[suzu_ud_2]") != std::string::npos);
    CHECK(is_file(user / "suzu_ud_2.dict.yaml") && !is_file(user / "build" / "suzu_ud_3.table.bin"));
    // 重新启用：合并结果与生效的那份相同，不重装
    CHECK(update(U, S, id2, "{\"enabled\":true}", &out) == SUZU_OK);
    CHECK(!install_next(U, &p));
    // 中途退出：下次启动恢复
    CHECK(update(U, S, id2, "{\"mode\":\"supplement\"}", &out) == SUZU_OK);
    CHECK(install_next(U, &p));
    CHECK(recover(U));
    CHECK(!is_file(R / "pending.txt"));
    // 全部删掉：合并词库为空，切换后补丁指向空列表、旧产物删除
    CHECK(update(U, S, id1, "{\"delete\":true}", &out) == SUZU_OK);
    CHECK(update(U, S, id2, "{\"delete\":true}", &out) == SUZU_OK);
    CHECK(!fs::exists(R / id1));
    CHECK(install_next(U, &p));
    CHECK(p.pack.empty() && p.prev_pack == "suzu_ud_2");
    CHECK(check_artifact(U, p, &why));
    commit_pending(U);
    CHECK(!is_file(user / "suzu_ud_2.dict.yaml"));
    CHECK(suzu::active_user_dict_pack(U).empty());
    CHECK(list(U, &out) == SUZU_OK && out.find("\"dicts\":[]") != std::string::npos);

    // 内置附加词库：固定 id，按文件权重合并；权重不高于主词库的同词同码跳过；重新导入替换旧的一份
    auto stage = [&](const std::string & body) {
        spit(g_root / "builtin.dict.yaml", "---\nname: colloquial\n...\n" + body);
        CHECK(preview(U, S, (g_root / "builtin.dict.yaml").u8string(), &out) == SUZU_OK);
        auto t = out.find("\"token\":\"");
        return out.substr(t + 9, out.find('"', t + 9) - t - 9);
    };
    CHECK(commit(U, S, stage("星宫荔枝\txing gong li zhi\t7\n荔枝\tli zhi\t3\n夜守\tye shou\t20\n"),
                 "{\"id\":\"../x\"}", &out) == SUZU_E_INVALID_ARGUMENT);
    CHECK(commit(U, S, stage("星宫荔枝\txing gong li zhi\t7\n荔枝\tli zhi\t3\n夜守\tye shou\t20\n"),
                 "{\"id\":\"colloquial\",\"mode\":\"source\",\"name\":\"口语句式\"}", &out) == SUZU_OK);
    CHECK(out.find("\"id\":\"colloquial\"") != std::string::npos && out.find("\"mode\":\"source\"") != std::string::npos);
    next = slurp(R / "next.dict.yaml");
    CHECK(has_line(next, "星宫荔枝\txing gong li zhi\t7"));
    CHECK(has_line(next, "夜守\tye shou\t20"));          // 高于主词库的 1：保留来源权重
    CHECK(next.find("荔枝\tli zhi") == std::string::npos);   // 主词库已有 50
    // 内置附加词库不算外部导入：manifest 记 builtin=1，外部条数为 0，界面据此只统计外部导入
    CHECK_EQ(kv_value(R / "colloquial" / "manifest.txt", "builtin"), std::string("1"));
    CHECK_EQ(kv_value(R / "next.txt", "user_entries"), std::string("0"));
    CHECK(kv_value(R / "next.txt", "entries") != "0");
    CHECK(list(U, &out) == SUZU_OK && out.find("\"next_user_entries\":0") != std::string::npos &&
          out.find("\"active_user_entries\":") != std::string::npos);
    CHECK(commit(U, S, stage("行星\thang xing\t9\n"), "{\"id\":\"colloquial\",\"mode\":\"source\"}", &out) == SUZU_OK);
    next = slurp(R / "next.dict.yaml");
    CHECK(has_line(next, "行星\thang xing\t9") && next.find("星宫荔枝") == std::string::npos);
    CHECK_EQ(slurp(R / "enabled.txt"), std::string("colloquial\n"));
    // 换用别的词库包：原权重按节点表换算，重新合并后生效
    set_source_weight_map({{0, 0}, {9, 900}, {100, 1000}});
    CHECK(compose(U, S, &why) == SUZU_OK);
    CHECK(has_line(slurp(R / "next.dict.yaml"), "行星\thang xing\t900"));
    set_source_weight_map({});
    CHECK(compose(U, S, &why) == SUZU_OK);
    CHECK(has_line(slurp(R / "next.dict.yaml"), "行星\thang xing\t9"));
    CHECK(update(U, S, "colloquial", "{\"enabled\":false}", &out) == SUZU_OK);
    CHECK(fs::exists(R / "colloquial") && !is_file(R / "next.dict.yaml"));
    CHECK(update(U, S, "colloquial", "{\"delete\":true}", &out) == SUZU_OK);

    // 待确认读音：skip 先不合并，校对或改成 include 后合并；统计区分已确定和待确认；搜索词和读音
    spit(g_root / "pending.txt", "行星\n喵喵喵\n星宫荔枝\n");
    CHECK(preview(U, S, (g_root / "pending.txt").u8string(), &out) == SUZU_OK);
    CHECK(out.find("\"low_confidence\":1") != std::string::npos && out.find("\"certain\":2") != std::string::npos);
    tk = out.find("\"token\":\"");
    const std::string token3 = out.substr(tk + 9, out.find('"', tk + 9) - tk - 9);
    CHECK(commit(U, S, token3, "{\"pending\":\"skip\"}", &out) == SUZU_OK);
    CHECK(out.find("\"pending\":\"skip\"") != std::string::npos);
    std::string id3;
    {
        auto q = out.find("\"id\":\"");
        id3 = out.substr(q + 6, out.find('"', q + 6) - q - 6);
    }
    next = slurp(R / "next.dict.yaml");
    CHECK(has_line(next, "喵喵喵\tmiao miao miao\t50") && next.find("行星") == std::string::npos);
    CHECK(entries(U, id3, "all", "xingx", 0, 50, &out) == SUZU_OK && out.find("\"matched\":1") != std::string::npos);
    CHECK(entries(U, id3, "all", "荔枝", 0, 50, &out) == SUZU_OK && out.find("星宫荔枝") != std::string::npos);
    CHECK(entries(U, id3, "low", "喵", 0, 50, &out) == SUZU_OK && out.find("\"matched\":0") != std::string::npos);
    CHECK(set_reading(U, S, id3, "行星", "xing xing", "hang xing", &out) == SUZU_OK);
    CHECK(slurp(R / "next.dict.yaml").find("行星") == std::string::npos);   // 改读音不立即合并
    CHECK(update(U, S, id3, "{}", &out) == SUZU_OK);
    CHECK(has_line(slurp(R / "next.dict.yaml"), "行星\thang xing\t50"));
    CHECK(update(U, S, id3, "{\"pending\":\"include\"}", &out) == SUZU_OK);
    CHECK(list(U, &out) == SUZU_OK && out.find("\"pending\":\"include\"") != std::string::npos);
    CHECK(update(U, S, id3, "{\"delete\":true}", &out) == SUZU_OK);

    // 安卓：主词典叫 suzu，在用户目录里，导入用户目录下的词库包目录；内置目录没有 rime_ice
    {
        const fs::path au = g_root / "ud-android", as = g_root / "ud-android-shared";
        fs::remove_all(au);
        fs::remove_all(as);
        fs::create_directories(au / "cn_dicts_frost");
        fs::create_directories(as);
        spit(au / "suzu.dict.yaml", "---\nname: suzu\nimport_tables:\n  - cn_dicts_frost/base\n...\n");
        spit(au / "cn_dicts_frost" / "base.dict.yaml", "---\nname: base\n...\n星\txing\t10\n宫\tgong\t30\n星宫\txing gong\t20\n");
        spit(g_root / "android.txt", "宫星\n");
        const std::string AU = au.u8string(), AS = as.u8string();
        CHECK(preview(AU, AS, (g_root / "android.txt").u8string(), &out) == SUZU_E_NOT_FOUND);   // 默认找 rime_ice
        set_main_dict("../x");
        CHECK_EQ(main_dict(), std::string("rime_ice"));   // 非法名字不改
        set_main_dict("suzu");
        CHECK(preview(AU, AS, (g_root / "android.txt").u8string(), &out) == SUZU_OK);
        CHECK(out.find("\"supplement\":20") != std::string::npos);
        auto t = out.find("\"token\":\"");
        CHECK(commit(AU, AS, out.substr(t + 9, out.find('"', t + 9) - t - 9), "{}", &out) == SUZU_OK);
        CHECK(has_line(slurp(au / "suzu_dicts" / "next.dict.yaml"), "宫星\tgong xing\t20"));
        set_main_dict("rime_ice");
    }
}

// 宿主上文推入层：只有当前活跃会话推入的上文可读，安全输入时一律读不到，失焦后清空
void test_dict_pack() {
    g_case = "dict_pack";
    dicts::set_main_dict("rime_ice");
    const std::string a(40, 'a'), b(40, 'b'), c(40, 'c');
    fs::path d = fresh_dir("dict_pack");
    fs::path shared = d / "shared", user = d / "user";
    fs::create_directories(shared / "cn_dicts");
    fs::create_directories(user);
    auto put = [](const fs::path & p, const std::string & text) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << text;
    };
    auto slurp = [](const fs::path & p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    put(shared / "dict_pack.lock", "pack\tfrost\ncommit\t" + a + "\n");
    put(shared / "suzu_pack.yaml", "patch:\n  schema/name: 白霜\n");
    put(shared / "rime_ice.dict.yaml", "---\nname: rime_ice\nimport_tables:\n  - cn_dicts/base\n...\n");
    put(shared / "cn_dicts/base.dict.yaml", "---\nname: base\n...\n你好\tni hao\t1\n");
    auto make_staging = [&](const std::string & commit) {
        fs::path s = d / "staging";
        fs::remove_all(s);
        put(s / "cn_dicts_frost/pack.main.yaml",
            "---\nname: suzu\nimport_tables:\n  - cn_dicts_frost/base\n  - cn_dicts_frost_cell/x\n...\n");
        put(s / "cn_dicts_frost/pack.lock", "pack\tfrost\ncommit\t" + commit + "\nlicense\tGPL-3.0\n");
        put(s / "cn_dicts_frost/base.dict.yaml", "---\nname: base\n...\n世界\tshi jie\t1\n");
        put(s / "cn_dicts_frost_cell/x.dict.yaml", "---\nname: x\n...\n星宫\txing gong\t1\n");
        return s;
    };
    std::string j;
    CHECK_EQ(dict_pack::status(user.u8string(), shared.u8string(), &j), SUZU_OK);
    CHECK(j.find("\"downloaded\":false") != std::string::npos && j.find(a) != std::string::npos);
    // 包里混了别的东西：拒绝，用户目录不动
    {
        fs::path s = make_staging(b);
        put(s / "evil.txt", "x");
        CHECK_EQ(dict_pack::install(user.u8string(), shared.u8string(), s.u8string(), &j), SUZU_E_VALIDATION);
        CHECK(!fs::exists(user / "rime_ice.dict.yaml") && !fs::exists(user / "cn_dicts_frost"));
    }
    // 正常安装：词库目录换进用户目录，主词典改名，补丁指向下载的目录，锁文件记下内置版本
    {
        fs::path s = make_staging(b);
        CHECK_EQ(dict_pack::install(user.u8string(), shared.u8string(), s.u8string(), &j), SUZU_OK);
        CHECK(j.find("\"downloaded\":true") != std::string::npos && j.find("\"commit\":\"" + b) != std::string::npos);
        CHECK(fs::is_regular_file(user / "cn_dicts_frost/base.dict.yaml"));
        CHECK(fs::is_regular_file(user / "cn_dicts_frost_cell/x.dict.yaml"));
        const std::string main = slurp(user / "rime_ice.dict.yaml");
        CHECK(main.find("name: rime_ice\n") != std::string::npos && main.find("name: suzu") == std::string::npos);
        CHECK(main.find("cn_dicts_frost_cell/x") != std::string::npos);
        const std::string patch = slurp(user / "suzu_pack.yaml");
        CHECK(patch.find("schema/name: 白霜") != std::string::npos);
        CHECK(patch.find("llm_rerank/lexicon_dir: cn_dicts_frost") != std::string::npos);
        CHECK(slurp(user / "dict_pack.lock").find("bundled\t" + a) != std::string::npos);
    }
    // 内置没变：保留下载版本
    CHECK(!dict_pack::reconcile(user.u8string(), shared.u8string()));
    CHECK(fs::exists(user / "rime_ice.dict.yaml"));
    // 再更新一次，旧目录被替换
    {
        fs::path s = make_staging(c);
        CHECK_EQ(dict_pack::install(user.u8string(), shared.u8string(), s.u8string(), &j), SUZU_OK);
        CHECK(j.find("\"commit\":\"" + c) != std::string::npos);
        CHECK(!fs::exists(user / ".cn_dicts_frost.old"));
    }
    // 安装包升级换了内置词库：下载版本删掉，回到内置
    put(shared / "dict_pack.lock", "pack\tfrost\ncommit\t" + b + "\n");
    CHECK(dict_pack::reconcile(user.u8string(), shared.u8string()));
    for (const char * f : {"rime_ice.dict.yaml", "suzu_pack.yaml", "dict_pack.lock", "cn_dicts_frost", "cn_dicts_frost_cell"})
        CHECK(!fs::exists(user / f));
    CHECK(!dict_pack::reconcile(user.u8string(), shared.u8string()));
    CHECK_EQ(dict_pack::status(user.u8string(), shared.u8string(), &j), SUZU_OK);
    CHECK(j.find("\"downloaded\":false") != std::string::npos && j.find("\"commit\":\"" + b) != std::string::npos);
    // 下载的和内置的同一版：也不再需要
    {
        fs::path s = make_staging(b);
        CHECK_EQ(dict_pack::install(user.u8string(), shared.u8string(), s.u8string(), &j), SUZU_OK);
        CHECK(dict_pack::reconcile(user.u8string(), shared.u8string()));
        CHECK(!fs::exists(user / "rime_ice.dict.yaml"));
    }
}

void test_ctxlink_host() {
    g_case = "ctxlink_host";
    const SuzuSession * a = reinterpret_cast<const SuzuSession *>(0x10);
    const SuzuSession * b = reinterpret_cast<const SuzuSession *>(0x20);
    std::string text;
    const char * src = nullptr;
    auto pick = [&] { text.clear(); src = nullptr; return suzu::ctxlink::pick(text, src); };

    ctxlink_bind_session(a, "com.example.editor", false, SUZU_CONTEXT_AX, "今天天气真不错", true);
    CHECK(pick() && text == "今天天气真不错" && std::strcmp(src, "ax") == 0);
    CHECK(suzu::ctxlink::fg_changed());
    CHECK(!suzu::ctxlink::fg_changed());   // 读一次就复位

    ctxlink_update_host_context(a, false, SUZU_CONTEXT_UIA, "明天要去医院");
    CHECK(pick() && text == "明天要去医院" && std::strcmp(src, "uia") == 0);
    // 不是活跃会话推来的上文丢弃
    ctxlink_update_host_context(b, false, SUZU_CONTEXT_AX, "别的窗口");
    CHECK(pick() && text == "明天要去医院");

    // 进入密码框：读不到，期间推来的上文也读不到；离开后要等新的推入
    ctxlink_update_host_context(a, true, SUZU_CONTEXT_AX, "密码框里的字");
    CHECK(!pick());
    ctxlink_bind_session(a, "com.example.editor", false, SUZU_CONTEXT_NONE, "", true);
    CHECK(!pick());
    CHECK(!suzu::ctxlink::fg_changed());   // 同一会话、同一应用不算切换前台

    ctxlink_update_host_context(a, false, SUZU_CONTEXT_TSF, "重新推入的上文");
    CHECK(pick() && text == "重新推入的上文" && std::strcmp(src, "tsf") == 0);
    suzu::ctxlink::edit_reset();
    CHECK(!pick());

    ctxlink_update_host_context(a, false, SUZU_CONTEXT_AX, "失焦前的上文");
    ctxlink_unbind_session(b);   // 不是活跃会话，不清
    CHECK(pick());
    ctxlink_unbind_session(a);
    CHECK(!pick());

    ctxlink_bind_session(b, "com.example.other", false, SUZU_CONTEXT_AX, "另一个应用", true);
    CHECK(suzu::ctxlink::fg_changed());
    ctxlink_unbind_session(b);
}

int run_all_tests(const fs::path & root, const std::string & only = std::string()) {
    g_root = root;
    fs::remove_all(g_root);
    fs::create_directories(g_root);
    if (!only.empty()) {
        // 定向运行一个用例（CTest 里单独登记，见 input-core/CMakeLists.txt）
        if (only == "pleroma_load_check") test_pleroma_load_check();
        else { std::fprintf(stderr, "unknown case: %s\n", only.c_str()); return 2; }
        std::printf("%d checks, %d failed\n", g_checks, g_failed);
        if (g_failed == 0) fs::remove_all(g_root);
        return g_failed ? 1 : 0;
    }

    test_breaker_busy();
    test_breaker_stall();
    test_breaker_crashes();
    test_breaker_build_and_switch();
    test_breaker_crash_trip_off();
    test_json();
    test_settings_describe_and_read();
    test_mixed_mode_settings();
    test_fuzzy_settings();
    test_android_settings_profile();
    test_settings_write();
    test_settings_hook();
    test_pleroma();
    test_pleroma_assets();
    test_pleroma_asset_integrity();
    test_pleroma_load_check();
    test_ctxlink_host();
    test_lexicon_sources();
    test_user_dicts();
    test_dict_pack();

    // 模型名录、SHA-256 校验与原子切换
    {
        g_case = "models_manager";
        fs::path d = fresh_dir("models");
        fs::path models_dir = d / "models";
        fs::path user_dir = d / "rime";
        fs::path stage_dir = d / "staging";
        fs::create_directories(models_dir);
        fs::create_directories(user_dir);
        fs::create_directories(stage_dir);

        fs::path staged_model = stage_dir / "fake.gguf";
        fs::path staged_vocab = stage_dir / "vocab.txt";
        {
            std::ofstream(staged_model, std::ios::binary) << "suzu-test-model-payload-12345";
            std::ofstream(staged_vocab, std::ios::binary) << "vocab-line-1\nvocab-line-2\n";
        }
        std::string model_sha, vocab_sha;
        uint64_t model_sz = 0, vocab_sz = 0;
        CHECK(suzu::input::models::sha256_file(staged_model.u8string(), &model_sha, &model_sz));
        CHECK(suzu::input::models::sha256_file(staged_vocab.u8string(), &vocab_sha, &vocab_sz));
        CHECK_EQ(model_sha.size(), (size_t)64);

        fs::path catalog = d / "models.json";
        {
            std::ofstream out(catalog, std::ios::binary);
            out << "{\"schema\":1,\"models\":[{\"id\":\"TEST1\",\"title\":\"Test Model\","
                << "\"repo\":\"test/repo\",\"revision\":\"abc\",\"file\":\"test1.gguf\","
                << "\"sha256\":\"" << model_sha << "\",\"size\":" << model_sz
                << ",\"vocab_sha256\":\"" << vocab_sha << "\",\"vocab_size\":" << vocab_sz
                << ",\"top_gate\":\"1.5\"}]}";
        }

        // 篡改文件必须被拒绝
        fs::path bad_model = stage_dir / "bad.gguf";
        { std::ofstream(bad_model, std::ios::binary) << "suzu-test-model-payload-99999"; }
        std::string err_json;
        CHECK_EQ(suzu::input::models::install_staged(
                     catalog.u8string(), "TEST1", bad_model.u8string(), staged_vocab.u8string(),
                     models_dir.u8string(), user_dir.u8string(), &err_json),
                 SUZU_E_VALIDATION);
        CHECK(err_json.find("sha256_mismatch") != std::string::npos);

        // 旧版本中途安装留下的权重不能单独激活。补齐词表后可以重试。
        const fs::path installed_model = models_dir / "test1.gguf";
        const fs::path installed_vocab = models_dir / "TEST1.vocab.txt";
        fs::copy_file(staged_model, installed_model);
        std::string list_json;
        CHECK_EQ(suzu::input::models::catalog_json(
                     catalog.u8string(), models_dir.u8string(), user_dir.u8string(), &list_json),
                 SUZU_OK);
        CHECK(list_json.find("\"installed\":false") != std::string::npos);
        CHECK_EQ(suzu::input::models::activate(catalog.u8string(), "TEST1", models_dir.u8string(),
                     user_dir.u8string(), &err_json),
                 SUZU_E_VALIDATION);
        CHECK(!fs::exists(user_dir / "suzu_active_model.json"));
        fs::remove(installed_model);

        // 词表发布失败时权重也尚未发布。
        fs::create_directory(installed_vocab);
        spit(installed_vocab / "block", "occupied");
        CHECK_EQ(suzu::input::models::install_staged(
                     catalog.u8string(), "TEST1", staged_model.u8string(), staged_vocab.u8string(),
                     models_dir.u8string(), user_dir.u8string(), &err_json),
                 SUZU_E_IO);
        CHECK(err_json.find("vocab_io_failed") != std::string::npos);
        CHECK(!fs::exists(installed_model));
        fs::remove_all(installed_vocab);

        // 更新词表后若权重发布失败，恢复安装前的词表。
        spit(installed_vocab, "old vocabulary");
        fs::create_directory(installed_model);
        spit(installed_model / "block", "occupied");
        CHECK_EQ(suzu::input::models::install_staged(
                     catalog.u8string(), "TEST1", staged_model.u8string(), staged_vocab.u8string(),
                     models_dir.u8string(), user_dir.u8string(), &err_json),
                 SUZU_E_IO);
        CHECK(err_json.find("install_io_failed") != std::string::npos);
        CHECK_EQ(slurp(installed_vocab), "old vocabulary");
        fs::remove_all(installed_model);

        // 正常校验并原子安装
        err_json.clear();
        CHECK_EQ(suzu::input::models::install_staged(
                     catalog.u8string(), "TEST1", staged_model.u8string(), staged_vocab.u8string(),
                     models_dir.u8string(), user_dir.u8string(), &err_json),
                 SUZU_OK);
        CHECK(fs::is_regular_file(models_dir / "test1.gguf"));
        CHECK(fs::is_regular_file(models_dir / "TEST1.vocab.txt"));

        CHECK_EQ(suzu::input::models::catalog_json(
                     catalog.u8string(), models_dir.u8string(), user_dir.u8string(), &list_json),
                 SUZU_OK);
        CHECK(list_json.find("\"installed\":true") != std::string::npos);
        CHECK(list_json.find("\"active\":true") != std::string::npos);

        // 删除：正在使用的不删；换掉激活模型后删得掉，再删一次也成功；名录里没有的报找不到
        err_json.clear();
        CHECK_EQ(suzu::input::models::remove(
                     catalog.u8string(), "TEST1", models_dir.u8string(), user_dir.u8string(), &err_json),
                 SUZU_E_VALIDATION);
        CHECK(err_json.find("model_in_use") != std::string::npos);
        CHECK(fs::is_regular_file(models_dir / "test1.gguf"));
        { std::ofstream(user_dir / "suzu_active_model.json", std::ios::binary) << "{\"active_id\":\"OTHER\"}\n"; }
        CHECK_EQ(suzu::input::models::remove(
                     catalog.u8string(), "TEST1", models_dir.u8string(), user_dir.u8string(), &err_json),
                 SUZU_OK);
        CHECK(!fs::exists(models_dir / "test1.gguf"));
        CHECK(!fs::exists(models_dir / "TEST1.vocab.txt"));
        CHECK_EQ(suzu::input::models::remove(
                     catalog.u8string(), "TEST1", models_dir.u8string(), user_dir.u8string(), &err_json),
                 SUZU_OK);
        CHECK_EQ(suzu::input::models::remove(
                     catalog.u8string(), "NOPE", models_dir.u8string(), user_dir.u8string(), &err_json),
                 SUZU_E_NOT_FOUND);
    }

    // 小狼毫迁移预览：只迁移 *.userdb.txt 快照（多机按 weasel_import_<id>/ 隔离），跳过 *.custom.yaml 和活的 *.userdb
    {
        g_case = "migration_manager";
        fs::path d = fresh_dir("migrate");
        fs::path src = d / "weasel_rime";
        fs::path dst_user = d / "suzu_rime";
        fs::path dst_models = d / "suzu_models";
        fs::path stage = d / "staging";
        fs::create_directories(src / "rime_ice.userdb");
        fs::create_directories(src / "sync" / "pc01");
        fs::create_directories(src / "sync" / "pc02");
        fs::create_directories(dst_user / "sync" / "weasel_import_pc01");
        fs::create_directories(dst_models);
        fs::create_directories(stage);

        {
            std::ofstream(src / "rime_ice.userdb" / "000001.ldb", std::ios::binary) << "live-leveldb";
            std::ofstream(src / "sync" / "pc01" / "rime_ice.userdb.txt", std::ios::binary) << "# pc01\n你好\tnihao\tc=5 d=1 t=1\n";
            std::ofstream(src / "sync" / "pc02" / "rime_ice.userdb.txt", std::ios::binary) << "# pc02\n世界\tshijie\tc=2 d=1 t=1\n";
            std::ofstream(src / "sync" / "pc01" / "extra.userdb.txt", std::ios::binary) << "# extra\n";
            std::ofstream(src / "default.custom.yaml", std::ios::binary) << "patch:\n  menu/page_size: 7\n";
            std::ofstream(src / "weasel.custom.yaml", std::ios::binary) << "patch:\n  style/font_point: 14\n";
            // 目标同步目录已存在同名快照用于测去重跳过
            std::ofstream(dst_user / "sync" / "weasel_import_pc01" / "extra.userdb.txt", std::ios::binary) << "existing-snapshot";
        }

        std::string preview;
        CHECK_EQ(suzu::input::migration::preview_json(
                     src.u8string(), dst_user.u8string(), dst_models.u8string(), &preview),
                 SUZU_OK);
        CHECK(preview.find("\"source_readonly\":true") != std::string::npos);
        CHECK(preview.find("\"total_files\":3") != std::string::npos);
        CHECK(preview.find("\"custom_config_files\":0") != std::string::npos);
        CHECK(preview.find("\"live_userdb_dirs\":1") != std::string::npos);
        CHECK(preview.find("\"conflict_files\":1") != std::string::npos);

        std::string res;
        CHECK_EQ(suzu::input::migration::execute_json(
                     src.u8string(), dst_user.u8string(), dst_models.u8string(), stage.u8string(),
                     "{\"overwrite_existing\":false}",
                     &res),
                 SUZU_OK);
        CHECK(res.find("\"copied_files\":2") != std::string::npos);
        CHECK(res.find("\"skipped_files\":1") != std::string::npos);
        CHECK(res.find("\"custom_config_files\":0") != std::string::npos);
        CHECK(res.find("\"source_untouched\":true") != std::string::npos);

        CHECK(fs::is_regular_file(dst_user / "sync" / "weasel_import_pc01" / "rime_ice.userdb.txt"));
        CHECK(fs::is_regular_file(dst_user / "sync" / "weasel_import_pc02" / "rime_ice.userdb.txt"));
        CHECK(!fs::exists(dst_user / "rime_ice.userdb"));
        CHECK(!fs::exists(dst_user / "default.custom.yaml"));
        CHECK(!fs::exists(dst_user / "weasel.custom.yaml"));
        CHECK(fs::is_regular_file(src / "sync" / "pc01" / "rime_ice.userdb.txt"));
        CHECK(fs::is_regular_file(src / "sync" / "pc02" / "rime_ice.userdb.txt"));
        CHECK(fs::is_regular_file(src / "rime_ice.userdb" / "000001.ldb"));
        std::string kept;
        { std::ifstream in(dst_user / "sync" / "weasel_import_pc01" / "extra.userdb.txt"); std::getline(in, kept); }
        CHECK_EQ(kept, std::string("existing-snapshot"));
    }

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    if (g_failed == 0) fs::remove_all(g_root);
    return g_failed ? 1 : 0;
}

#if defined(_WIN32)
int wmain(int argc, wchar_t ** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: suzu_core_unit_tests <scratch-dir> [case]\n");
        return 2;
    }
    std::string only;
    if (argc > 2) for (const wchar_t * p = argv[2]; *p; ++p) only.push_back(static_cast<char>(*p));   // 用例名只有 ASCII
    return run_all_tests(fs::path(argv[1]), only);
}
#else
int main(int argc, char ** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: suzu_core_unit_tests <scratch-dir> [case]\n");
        return 2;
    }
    return run_all_tests(fs::u8path(argv[1]), argc > 2 ? std::string(argv[2]) : std::string());
}
#endif
