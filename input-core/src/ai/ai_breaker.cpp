#include "ai/ai_breaker.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "util/json_lite.h"

namespace suzu::input {

namespace {

std::filesystem::path utf8_join_path(const std::string & dir, const char * name) {
    if (dir.empty()) return std::filesystem::u8path(name);
    return std::filesystem::u8path(dir) / std::filesystem::u8path(name);
}

int open_marker(const std::filesystem::path & path, char * prev) {
    *prev = 0;
#if defined(_WIN32)
    int fd = _wopen(path.c_str(), _O_RDWR | _O_CREAT | _O_BINARY | _O_NOINHERIT, _S_IREAD | _S_IWRITE);
    if (fd < 0) return -1;
    char c;
    if (_read(fd, &c, 1) == 1) *prev = c;
#else
    int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    char c;
    if (::pread(fd, &c, 1, 0) == 1) *prev = c;
#endif
    return fd;
}

const char * trip_name(BreakerTrip t) {
    switch (t) {
        case BreakerTrip::None: return "none";
        case BreakerTrip::Crashes: return "crashes";
        case BreakerTrip::Stalled: return "stalled";
    }
    return "none";
}

}  // namespace

AiBreaker::AiBreaker(std::string state_dir, std::string build_id, bool available, BreakerPolicy policy, Hooks hooks)
    : state_dir_(std::move(state_dir)), build_id_(std::move(build_id)), available_(available), policy_(policy),
      hooks_(std::move(hooks)) {
    st_.available = available_;
    crash_trip_ = policy_.crash_trip;
}

AiBreaker::~AiBreaker() {
    int fd = run_fd_.exchange(-1);
    if (fd >= 0) {
#if defined(_WIN32)
        _close(fd);
#else
        ::close(fd);
#endif
    }
}

int64_t AiBreaker::now() const {
    if (hooks_.now_ms) return hooks_.now_ms();
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

bool AiBreaker::allowed_locked() const {
    return available_ && st_.user_enabled && st_.trip != BreakerTrip::Crashes && !exited_;
}

bool AiBreaker::active_locked() const { return allowed_locked(); }

void AiBreaker::notify_locked() {
    if (hooks_.changed) hooks_.changed();
}

void AiBreaker::write_marker(char m) noexcept {
    int fd = run_fd_.load(std::memory_order_acquire);
    if (fd < 0) return;
    const char buf[2] = {m, '\n'};
#if defined(_WIN32)
    _lseek(fd, 0, SEEK_SET);
    (void)_write(fd, buf, 2);
#else
    (void)::pwrite(fd, buf, 2, 0);
#endif
}

void AiBreaker::mark_planned_exit() noexcept { write_marker('P'); }

void AiBreaker::load_locked() {
    std::ifstream in(utf8_join_path(state_dir_, state_file_name()));
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        char * end = nullptr;
        long long n = std::strtoll(v.c_str(), &end, 10);
        bool num_ok = end && *end == '\0' && !v.empty();
        if (k == "build") saved_build_ = v;
        if (!num_ok) continue;
        if (k == "enabled") st_.user_enabled = n != 0;
        else if (k == "crashes") st_.consecutive_crashes = (uint32_t)std::max(0LL, n);
        else if (k == "trip" && n == (long long)BreakerTrip::Crashes) st_.trip = BreakerTrip::Crashes;   // 只有崩溃熔断跨进程
        else if (k == "tripped_at") st_.tripped_at_unix_ms = n;
        else if (k == "total_crashes") st_.total_crashes = (uint64_t)std::max(0LL, n);
        else if (k == "total_trips") st_.total_trips = (uint64_t)std::max(0LL, n);
        else if (k == "total_stalls") st_.total_stalls = (uint64_t)std::max(0LL, n);
    }
    if (st_.trip == BreakerTrip::None) st_.tripped_at_unix_ms = 0;
}

bool AiBreaker::save_locked() {
    if (state_dir_.empty()) { st_.persisted = false; return false; }
    const bool crash_trip = st_.trip == BreakerTrip::Crashes;
    std::ostringstream o;
    o << "# Suzu AI 熔断状态，由输入法维护。删除本文件等于手动恢复\n"
      << "version=2\n"
      << "build=" << build_id_ << "\n"
      << "enabled=" << (st_.user_enabled ? 1 : 0) << "\n"
      << "crashes=" << st_.consecutive_crashes << "\n"
      << "trip=" << (crash_trip ? (int)BreakerTrip::Crashes : 0) << "\n"
      << "tripped_at=" << (crash_trip ? st_.tripped_at_unix_ms : 0) << "\n"
      << "total_crashes=" << st_.total_crashes << "\n"
      << "total_trips=" << st_.total_trips << "\n"
      << "total_stalls=" << st_.total_stalls << "\n";
    const std::filesystem::path path = utf8_join_path(state_dir_, state_file_name());
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) { st_.persisted = false; return false; }
        out << o.str();
        out.flush();
        if (!out) {
            st_.persisted = false;
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::error_code ec2;
        std::filesystem::remove(tmp, ec2);
        st_.persisted = false;
        return false;
    }
    st_.persisted = true;
    return true;
}

bool AiBreaker::start() {
    std::lock_guard<std::mutex> lk(mu_);
    if (started_) return st_.persisted;
    started_ = true;
    load_locked();

    char prev = 0;
    if (!state_dir_.empty()) {
        int fd = open_marker(utf8_join_path(state_dir_, run_file_name()), &prev);
        run_fd_.store(fd, std::memory_order_release);
    }

    // 新构建：因崩溃熔断的给一次机会（新版本可能修好了）
    if (!saved_build_.empty() && saved_build_ != build_id_ && st_.trip == BreakerTrip::Crashes) {
        st_.trip = BreakerTrip::None;
        st_.tripped_at_unix_ms = 0;
        st_.consecutive_crashes = 0;
    }
    if (prev == 'A') {
        st_.total_crashes++;
        if (crash_trip_) st_.consecutive_crashes++;
    }
    if (!crash_trip_) {   // 崩溃熔断关着：只记累计数，已有的熔断解除
        if (st_.trip == BreakerTrip::Crashes) {
            st_.trip = BreakerTrip::None;
            st_.tripped_at_unix_ms = 0;
        }
        st_.consecutive_crashes = 0;
    }
    if (crash_trip_ && st_.trip == BreakerTrip::None && st_.consecutive_crashes >= policy_.crash_threshold) {
        st_.trip = BreakerTrip::Crashes;
        st_.tripped_at_unix_ms = now();
        st_.total_trips++;
    }

    bool ok = save_locked() && run_fd_.load() >= 0;
    sync_allowed_locked(false);
    return ok;
}

// 把“是否允许”同步给引擎与运行标记；notify 为 true 时变化后通知前端
void AiBreaker::sync_allowed_locked(bool notify) {
    const bool allowed = allowed_locked();
    st_.allowed = allowed;
    if (exited_) return;
    if (applied_once_ && allowed == last_allowed_) return;
    const bool first = !applied_once_;
    applied_once_ = true;
    last_allowed_ = allowed;
    if (allowed) allowed_since_ = now();
    write_marker(allowed ? 'A' : 'R');
    if (hooks_.apply) hooks_.apply(allowed);
    if (notify && !first) notify_locked();
}

void AiBreaker::maybe_mark_stable_locked() {
    if (st_.consecutive_crashes == 0 || !last_allowed_) return;
    if (now() - allowed_since_ < policy_.stable_ms) return;
    st_.consecutive_crashes = 0;
    save_locked();
}

// 机器忙：暂停一档。暂停结束后的下一次请求是试探
void AiBreaker::start_pause_locked() {
    int64_t ms = policy_.pause_first_ms;
    for (uint32_t i = 0; i < st_.pause_level && ms < policy_.pause_max_ms; i++) ms *= 2;
    ms = std::min(ms, policy_.pause_max_ms);
    st_.pause_level++;
    st_.busy_until_unix_ms = now() + ms;
    st_.consecutive_timeouts = 0;
    st_.total_pauses++;
    probing_ = true;
    if (hooks_.pause) hooks_.pause(ms);
    notify_locked();
}

void AiBreaker::clear_pause_locked() {
    const bool was = probing_ || st_.pause_level > 0;
    st_.pause_level = 0;
    st_.busy_until_unix_ms = 0;
    probing_ = false;
    if (was && hooks_.pause) hooks_.pause(0);
}

// 疑似卡死：关上闸门（引擎随即请求取消该任务）。模型资源留给工作线程，这里不卸载
void AiBreaker::enter_stall_locked() {
    st_.trip = BreakerTrip::Stalled;
    st_.tripped_at_unix_ms = now();
    st_.consecutive_timeouts = 0;
    st_.total_stalls++;
    st_.total_trips++;
    if (hooks_.set_fault) hooks_.set_fault(true);
    save_locked();   // 只为累计计数，卡死本身不跨进程
    notify_locked();
}

// 卡住的任务退出了才解除闸门，然后按最长一档暂停，再试探
void AiBreaker::try_recover_stall_locked() {
    if (st_.trip != BreakerTrip::Stalled) return;
    if (hooks_.job_running && hooks_.job_running()) return;
    st_.trip = BreakerTrip::None;
    st_.tripped_at_unix_ms = 0;
    if (hooks_.set_fault) hooks_.set_fault(false);
    int64_t ms = policy_.pause_first_ms;
    uint32_t level = 0;
    while (ms < policy_.pause_max_ms) { ms *= 2; level++; }
    st_.pause_level = level;
    start_pause_locked();   // 内含通知
}

void AiBreaker::on_outcome(BreakerOutcome outcome) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!active_locked()) return;   // 关闭或崩溃熔断后迟到的结果不计
    if (st_.trip == BreakerTrip::Stalled) {
        try_recover_stall_locked();
        return;
    }
    if (outcome == BreakerOutcome::Ok) {
        st_.consecutive_timeouts = 0;
        const bool was_busy = probing_ || st_.pause_level > 0;
        clear_pause_locked();
        if (was_busy) notify_locked();
        maybe_mark_stable_locked();
        return;
    }
    if (outcome == BreakerOutcome::Deferred) {
        // 显式异步延后：不计入软超时暂停，但仍检查工作线程是否卡死（无心跳进展）
        if (hooks_.stall_ms && hooks_.stall_ms() >= (double)policy_.hang_ms) {
            clear_pause_locked();
            enter_stall_locked();
        }
        return;
    }
    if (outcome != BreakerOutcome::Timeout) return;
    st_.total_timeouts++;
    // 先区分卡死与忙：任务长时间没有进展才算卡死，墙钟慢但心跳在动只算忙
    if (hooks_.stall_ms && hooks_.stall_ms() >= (double)policy_.hang_ms) {
        clear_pause_locked();
        enter_stall_locked();
        return;
    }
    st_.consecutive_timeouts++;
    if (probing_ || st_.consecutive_timeouts >= policy_.soft_threshold) start_pause_locked();
}

void AiBreaker::on_activate() {
    std::lock_guard<std::mutex> lk(mu_);
    maybe_mark_stable_locked();
    if (active_locked()) try_recover_stall_locked();
}

void AiBreaker::set_user_enabled(bool enabled) {
    std::lock_guard<std::mutex> lk(mu_);
    if (st_.user_enabled == enabled) return;
    st_.user_enabled = enabled;
    save_locked();
    const bool before = last_allowed_;
    sync_allowed_locked(true);
    // 允许与否没变（例如崩溃熔断中关掉开关）时，开关本身也是对外可见的变化
    if (before == last_allowed_) notify_locked();
}

void AiBreaker::set_crash_trip(bool on) {
    std::lock_guard<std::mutex> lk(mu_);
    if (crash_trip_ == on) return;
    crash_trip_ = on;
    if (on) return;   // 打开只影响之后的启动计数
    const bool was = st_.trip == BreakerTrip::Crashes;
    if (was) {
        st_.trip = BreakerTrip::None;
        st_.tripped_at_unix_ms = 0;
    }
    st_.consecutive_crashes = 0;
    save_locked();
    const bool before = last_allowed_;
    sync_allowed_locked(true);
    if (was && before == last_allowed_) notify_locked();
}

void AiBreaker::reset() {
    std::lock_guard<std::mutex> lk(mu_);
    const BreakerTrip was = st_.trip;
    const bool was_busy = probing_ || st_.pause_level > 0;
    if (st_.trip == BreakerTrip::Crashes) {
        st_.trip = BreakerTrip::None;
        st_.tripped_at_unix_ms = 0;
    }
    st_.consecutive_crashes = 0;
    st_.consecutive_timeouts = 0;
    clear_pause_locked();
    save_locked();
    const bool before = last_allowed_;
    sync_allowed_locked(true);
    if (st_.trip == BreakerTrip::Stalled) {
        try_recover_stall_locked();          // 任务已退出就恢复（随后暂停一档再试探），否则闸门保持
        if (st_.trip == BreakerTrip::None) {
            clear_pause_locked();            // 手动恢复不必等：立即放行
            notify_locked();
        }
        return;
    }
    if ((was != BreakerTrip::None || was_busy) && before == last_allowed_) notify_locked();
}

void AiBreaker::clean_exit() {
    std::lock_guard<std::mutex> lk(mu_);
    if (exited_) return;
    exited_ = true;
    write_marker('C');
}

BreakerStatus AiBreaker::status() const {
    std::lock_guard<std::mutex> lk(mu_);
    BreakerStatus s = st_;
    s.busy = st_.busy_until_unix_ms > 0 && now() < st_.busy_until_unix_ms;
    if (!s.busy) s.busy_until_unix_ms = 0;
    return s;
}

std::string AiBreaker::diagnostics_json() const {
    BreakerStatus s = status();
    std::ostringstream o;
    o << "{\"available\":" << (s.available ? "true" : "false")
      << ",\"user_enabled\":" << (s.user_enabled ? "true" : "false")
      << ",\"allowed\":" << (s.allowed ? "true" : "false")
      << ",\"trip\":" << json::quote(trip_name(s.trip))
      << ",\"busy\":" << (s.busy ? "true" : "false")
      << ",\"busy_until_unix_ms\":" << s.busy_until_unix_ms
      << ",\"pause_level\":" << s.pause_level
      << ",\"consecutive_crashes\":" << s.consecutive_crashes
      << ",\"consecutive_timeouts\":" << s.consecutive_timeouts
      << ",\"tripped_at_unix_ms\":" << s.tripped_at_unix_ms
      << ",\"total_crashes\":" << s.total_crashes
      << ",\"total_trips\":" << s.total_trips
      << ",\"total_timeouts\":" << s.total_timeouts
      << ",\"total_pauses\":" << s.total_pauses
      << ",\"total_stalls\":" << s.total_stalls
      << ",\"crash_threshold\":" << policy_.crash_threshold
      << ",\"soft_threshold\":" << policy_.soft_threshold
      << ",\"hang_ms\":" << policy_.hang_ms
      << ",\"persisted\":" << (s.persisted ? "true" : "false") << "}";
    return o.str();
}

}  // namespace suzu::input
