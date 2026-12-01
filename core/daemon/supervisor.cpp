#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include "daemon/supervisor.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "daemon/server.h"
#include "daemon/status.h"
#include "ipc/frame.h"
#include "runtime/log.h"

namespace suzu::daemon {

namespace {

std::atomic<bool> g_stop{false};
void on_term(int) { g_stop.store(true); }

bool ping_child(int port, int timeout_ms) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    bool ok = false;
    int r = connect(fd, (struct sockaddr *)&a, sizeof a);
    if ((r == 0 || errno == EINPROGRESS) && ipc::wait_fd(fd, POLLOUT, ipc::mono_ms() + timeout_ms)) {
        int err = 0;
        socklen_t el = sizeof err;
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
        std::vector<std::string> rep;
        ok = err == 0 && ipc::send_frame(fd, {"B"}, timeout_ms) && ipc::recv_frame(fd, rep, timeout_ms, timeout_ms) && !rep.empty() &&
             rep[0] == "PONG";
    }
    close(fd);
    return ok;
}

std::string describe_status(int st) {
    char b[64];
    if (WIFEXITED(st)) { snprintf(b, sizeof b, "exit %d", WEXITSTATUS(st)); return b; }
    if (WIFSIGNALED(st)) {
        int s = WTERMSIG(st);
        const char * n = s == SIGKILL ? "SIGKILL" : s == SIGSEGV ? "SIGSEGV" : s == SIGABRT ? "SIGABRT"
                       : s == SIGBUS ? "SIGBUS" : s == SIGTERM ? "SIGTERM" : s == SIGILL ? "SIGILL" : "signal";
        snprintf(b, sizeof b, "signal %d (%s)", s, n);
        return b;
    }
    return "unknown";
}

bool sleep_interruptible(int ms) {
    for (int i = 0; i < ms / 100 && !g_stop.load(); i++) usleep(100 * 1000);
    return !g_stop.load();
}

}  // namespace

// Trime 被卸载后（孤儿退出）删掉 App 复制过来的文件：程序、模型、词表、参数记录和日志，约 60 MB。
// 只在日志目录里有 args（由 App 的启动脚本写入）时才删，并且只删日志目录里的这几个文件，
// 不碰同目录里其他文件（例如手动推上去做实验的模型），也不碰主机上测试时用的模型。
static void remove_managed_files(const Options & opt) {
    const std::string d = opt.log_dir;
    if (d.empty() || access((d + "/args").c_str(), F_OK) != 0) return;
    auto in_dir = [&](const std::string & p) { return p.size() > d.size() + 1 && p.compare(0, d.size() + 1, d + "/") == 0; };
    std::vector<std::string> files = {d + "/rimellmd", d + "/suzu.gguf", d + "/suzu.vocab.txt", d + "/daemon.log", d + "/args"};
    if (in_dir(opt.model)) files.push_back(opt.model);
    if (in_dir(opt.student_vocab)) files.push_back(opt.student_vocab);
    for (const auto & f : files) unlink(f.c_str());
    unlink((d + "/rime_llm_log.txt").c_str());   // 最后删日志：上面的 log_event 已经写完
}

int run_supervisor(Options opt) {
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);
    mkdir(opt.log_dir.c_str(), 0775);
    log_set_dir(opt.log_dir);
    char self[1024];
#ifdef __APPLE__
    uint32_t size = sizeof self;
    if (_NSGetExecutablePath(self, &size) != 0) { fprintf(stderr, "_NSGetExecutablePath failed\n"); return 1; }
#else
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n <= 0) { fprintf(stderr, "readlink /proc/self/exe failed\n"); return 1; }
    self[n] = 0;
#endif
    int backoff = 1;
    log_event("supervisor up");
    while (!g_stop.load()) {
        std::vector<std::string> args = {self, "--child", "--restarts", std::to_string(opt.restarts), "--last-exit", opt.last_exit};
        for (auto & a : opt.raw_args) args.push_back(a);
        std::vector<char *> av;
        for (auto & s : args) av.push_back(const_cast<char *>(s.c_str()));
        av.push_back(nullptr);
        pid_t pid = fork();
        if (pid < 0) { sleep_interruptible(2000); continue; }
        if (pid == 0) { execv(self, av.data()); _exit(127); }

        long long start = ipc::mono_ms();
        const int beat = opt.heartbeat_ms;
        const int ping_timeout = std::min(1500, beat);
        long long next_ping = start + beat * 10 / 3;   // 给工作进程留足启动时间（默认 10 秒）
        int fails = 0, st = 0;
        std::string reason;
        for (;;) {
            if (waitpid(pid, &st, WNOHANG) == pid) { reason = describe_status(st); break; }
            if (g_stop.load()) {
                kill(pid, SIGTERM);
                for (int i = 0; i < 30; i++) { if (waitpid(pid, &st, WNOHANG) == pid) return 0; usleep(100 * 1000); }
                kill(pid, SIGKILL);
                waitpid(pid, &st, 0);
                log_event("supervisor stopped");
                return 0;
            }
            long long now = ipc::mono_ms();
            if (now >= next_ping) {
                next_ping = now + beat;
                fails = ping_child(opt.port, ping_timeout) ? 0 : fails + 1;
                if (fails >= 3) {
                    log_event("worker unresponsive, killing");
                    kill(pid, SIGKILL);
                    waitpid(pid, &st, 0);
                    reason = "hung (no heartbeat, killed by supervisor)";
                    break;
                }
            }
            usleep(200 * 1000);
        }
        if (g_stop.load()) return 0;
        if (WIFEXITED(st) && WEXITSTATUS(st) == kOrphanExit) {
            log_event("worker exited as orphan (Trime data dir gone); supervisor exiting");
            remove_managed_files(opt);
            return 0;
        }
        if (WIFEXITED(st) && WEXITSTATUS(st) == kPortOccupiedExit) {
            log_event("port occupied; leaving the active worker and its status intact");
            return 2;
        }
        long long up_s = (ipc::mono_ms() - start) / 1000;
        opt.restarts++;
        opt.last_exit = reason + " after " + std::to_string(up_s) + "s";
        backoff = up_s >= 60 ? 1 : std::min(backoff * 2, opt.max_backoff_s);
        log_event("worker exited: %s; restart in %ds (restarts=%d)", opt.last_exit.c_str(), backoff, opt.restarts);
        write_file_atomic(status_path(opt), build_supervisor_status(opt, "restarting", backoff), 0664);
        if (!sleep_interruptible(backoff * 1000)) break;
    }
    return 0;
}

}  // namespace suzu::daemon
