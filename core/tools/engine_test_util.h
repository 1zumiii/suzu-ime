#pragma once
// suzu_engine_test 各源文件共用：PASS/FAIL 计数、文件与进程小工具、调用方 Caller
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#include <psapi.h>
#include <tlhelp32.h>
#else
#include <unistd.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#endif
#endif

#include "runtime/engine.h"
#include "model/vocab.h"
#include "runtime/log.h"

namespace fs = std::filesystem;

namespace engine_test {

using suzu::Engine;
using suzu::ScoreStatus;


inline int g_fails = 0;
inline void check(const std::string & name, bool cond, const std::string & extra = "") {
    std::printf("%s %s%s\n", cond ? "PASS" : "FAIL", name.c_str(), extra.empty() ? "" : ("  [" + extra + "]").c_str());
    std::fflush(stdout);
    if (!cond) g_fails++;
}
inline int finish() {
    std::printf("%s\n", g_fails == 0 ? "ALL OK" : (std::to_string(g_fails) + " FAILED").c_str());
    std::fflush(stdout);
    return g_fails == 0 ? 0 : 1;
}

inline double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}
inline void sleep_ms(double ms) { std::this_thread::sleep_for(std::chrono::microseconds((long long)(ms * 1000))); }

inline std::string join(const std::vector<std::string> & v, const char * sep) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) s += (i ? sep : "") + v[i];
    return s;
}

inline std::string read_file(const fs::path & p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
inline void write_file(const fs::path & p, const std::string & s) {
    std::ofstream f(p, std::ios::binary);
    f << s;
}

// 状态 JSON 里某个整数字段（第一次出现）
inline std::optional<long long> status_int(const std::string & st, const std::string & pattern) {
    std::smatch m;
    if (std::regex_search(st, m, std::regex(pattern + "(\\d+)"))) return std::stoll(m[1].str());
    return std::nullopt;
}

// 本进程的内存（MB）与线程数：卸载模型后应还回内存，反复配置与重新初始化不泄漏线程
inline std::optional<long> self_mem_mb() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc))) return std::nullopt;
    return (long)(pmc.PrivateUsage / (1024 * 1024));
#elif defined(__APPLE__)
    // R8 的只读映射不计入 phys_footprint。与 Linux 一样检查卸载时释放的驻留页。
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS)
        return std::nullopt;
    return (long)(info.resident_size / (1024 * 1024));
#else
    std::ifstream f("/proc/self/status");
    std::string line;
    while (std::getline(f, line))
        if (line.rfind("VmRSS:", 0) == 0) return std::stol(line.substr(6)) / 1024;
    return std::nullopt;
#endif
}

inline int self_threads() {
#if defined(_WIN32)
    DWORD pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return -1;
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    int n = 0;
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
        if (te.th32OwnerProcessID == pid) n++;
    CloseHandle(snap);
    return n;
#elif defined(__APPLE__)
    std::string cmd = "ps -M -p " + std::to_string(getpid()) + " | tail -n +2 | wc -l";
    FILE * f = popen(cmd.c_str(), "r");
    if (!f) return -1;
    int v = -1;
    if (std::fscanf(f, "%d", &v) != 1) v = -1;
    pclose(f);
    return v;
#else
    int n = 0;
    std::error_code ec;
    for (auto it = fs::directory_iterator("/proc/self/task", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) n++;
    return n;
#endif
}

// 调用方：与桌面端宿主相同的两档时限（第一阶段与现场解码另一段上文），以及按分数排好的结果
struct Caller {
    Engine & e;
    double budget_ms = 40;
    double sync_budget_ms = 70;
    std::map<std::string, double> last_scores;

    struct Ranked {
        bool ok = false;
        std::string why;
        std::vector<std::string> order;
    };
    Ranked rank(const suzu::ScoreResult & r) {
        Ranked out;
        if (r.status != ScoreStatus::Ok) { out.why = suzu::score_reason(r.status); return out; }
        std::vector<int> idx(r.cands.size());
        std::iota(idx.begin(), idx.end(), 0);
        std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) { return r.scores[a] > r.scores[b]; });
        last_scores.clear();
        for (size_t i = 0; i < r.cands.size(); i++) last_scores[r.cands[i]] = r.scores[i];
        out.ok = true;
        for (int i : idx) out.order.push_back(r.cands[i]);
        return out;
    }
    Ranked score(const std::string & ctx, const std::vector<std::string> & cands, bool allow_sync = true) {
        return rank(e.score(ctx, cands, allow_sync ? sync_budget_ms : budget_ms));
    }
    suzu::GenResult generate(const std::string & ctx, const std::string & in, int k, bool allow_sync = true) {
        return e.generate(ctx, in, k, allow_sync ? sync_budget_ms : budget_ms);
    }
    std::string status() const { return "{" + e.status_fields() + "}"; }
    std::optional<int> word_freq(const std::string & w) const {
        int v = e.word_weight(w);
        if (v < 0) return std::nullopt;
        return v;
    }
    template <class F> void config(F f) {
        suzu::EngineConfig c = e.config();
        f(c);
        e.set_config(c);
    }
};

// 联想（Engine::predict）的检查，见 engine_predict_test.cpp
void check_predict(Caller & c, const std::string & ctx);

}  // namespace engine_test
