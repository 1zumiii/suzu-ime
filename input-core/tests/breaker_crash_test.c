/* 崩溃熔断的故障注入：只经过 suzu_core.h，在子进程里制造真实的段错误、被杀和计划内退出，
 * 由父进程检查下一次启动时核心读到的熔断状态。验收点：
 *   1. AI 开着时连续 3 次崩溃后熔断，之后再崩溃不再计数（不会循环崩溃）。
 *   2. 熔断后输入法照常创建核心与会话，按键不等待模型。
 *   3. 计划内退出（SIGTERM 里调用 suzu_core_mark_planned_exit）和干净退出都不计为崩溃。
 *   4. 手动恢复后放行模型请求，并通过事件回调通知前端。
 *   5. 设置里关掉崩溃保护（默认关）时崩溃不计数，已有的熔断在下次启动时解除。
 * 用法：suzu_breaker_crash_test <临时目录>（目录会被清空）。本构建不含推理核心时跳过（返回 77）。 */
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "suzu_core.h"

static char g_dir[4096];
static SuzuCore *volatile g_core = NULL;
static volatile int g_events = 0;

static void on_event(void *user, SuzuEventType type, SuzuSession *session, const char *detail) {
  (void)user;
  (void)session;
  (void)detail;
  if (type == SUZU_EVENT_AI_STATE_CHANGED) g_events++;
}

static SuzuCore *make_core(void) {
  SuzuCoreConfig cfg;
  SuzuCore *core = NULL;
  SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
  cfg.shared_data_dir = g_dir;
  cfg.user_data_dir = g_dir;
  cfg.state_dir = g_dir;
  cfg.app_name = "rime.suzu.test";
  cfg.event_callback = on_event;
  if (suzu_core_create(&cfg, &core) != SUZU_OK) return NULL;
  return core;
}

static SuzuAiStatus status_of(SuzuCore *core) {
  SuzuAiStatus st;
  SUZU_STRUCT_INIT(SuzuAiStatus, st);
  if (suzu_core_ai_get_status(core, &st) != SUZU_OK) st.state = -1;
  return st;
}

static int set_crash_guard(int on) {
  char *errs = NULL;
  SuzuStatus st = suzu_settings_write_json(g_dir, on ? "{\"suzu_ai/crash_breaker\":true}" : "{\"suzu_ai/crash_breaker\":false}", &errs);
  if (errs) suzu_string_free(errs);
  return st == SUZU_OK ? 0 : 1;
}

static int fail(const char *what) {
  fprintf(stderr, "FAIL: %s\n", what);
  return 1;
}

/* 在子进程里跑 fn，返回子进程的结束方式：正数为退出码，负数为 -信号 */
static int run_child(int (*fn)(void)) {
  pid_t pid = fork();
  if (pid < 0) return 1000;
  if (pid == 0) _exit(fn());
  int status = 0;
  if (waitpid(pid, &status, 0) < 0) return 1001;
  if (WIFSIGNALED(status)) return -WTERMSIG(status);
  return WEXITSTATUS(status);
}

/* ---------------------------------------------------------------- 子进程 */

static int child_segv(void) {
  SuzuCore *core = make_core();
  if (!core) return 3;
  /* 恢复默认处理，然后真的访问空指针 */
  signal(SIGSEGV, SIG_DFL);
  volatile int *p = NULL;
  *p = 1;
  return 4;
}

static int child_killed(void) {
  SuzuCore *core = make_core();
  if (!core) return 3;
  raise(SIGKILL);
  return 4;
}

static void on_term(int sig) {
  (void)sig;
  suzu_core_mark_planned_exit(g_core);
  _exit(0);
}

static int child_planned(void) {
  g_core = make_core();
  if (!g_core) return 3;
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_handler = on_term;
  sigaction(SIGTERM, &sa, NULL);
  raise(SIGTERM);
  return 4;
}

static int expect_crashes;
static int expect_tripped;

static int child_check(void) {
  SuzuCore *core = make_core();
  if (!core) return 3;
  SuzuAiStatus st = status_of(core);
  int ok = (int)st.consecutive_crashes == expect_crashes &&
           (expect_tripped ? (st.state == SUZU_AI_TRIPPED && st.trip_reason == SUZU_TRIP_CRASHES && st.tripped_at_unix_ms > 0)
                           : (st.state != SUZU_AI_TRIPPED && st.trip_reason == SUZU_TRIP_NONE && st.tripped_at_unix_ms == 0));
  if (!ok)
    fprintf(stderr, "  child_check: crashes=%u state=%d reason=%d (want crashes=%d tripped=%d)\n", st.consecutive_crashes,
            st.state, st.trip_reason, expect_crashes, expect_tripped);
  /* 熔断与否都不影响输入：会话可建、按键立即返回 */
  SuzuSession *s = NULL;
  const SuzuSnapshot *snap = NULL;
  SuzuHostInfo host;
  SUZU_STRUCT_INIT(SuzuHostInfo, host);
  host.app_id = "com.apple.TextEdit";
  if (suzu_session_create(core, &s) != SUZU_OK) return 5;
  if (suzu_session_activate(s, &host, &snap) != SUZU_OK) return 6;
  if (expect_tripped && snap->ai_state != SUZU_AI_TRIPPED) ok = 0;
  suzu_snapshot_release(snap);
  if (suzu_session_process_key(s, 'a', 0, &snap) != SUZU_OK) return 7;
  suzu_snapshot_release(snap);
  suzu_session_destroy(s);
  /* 干净退出不改变计数，检查本身不影响下一轮 */
  suzu_core_destroy(core);
  return ok ? 0 : 2;
}

static int child_reset(void) {
  SuzuCore *core = make_core();
  if (!core) return 3;
  if (status_of(core).state != SUZU_AI_TRIPPED) return 2;
  if (suzu_core_ai_reset_breaker(core) != SUZU_OK) return 4;
  SuzuAiStatus st = status_of(core);
  if (st.state == SUZU_AI_TRIPPED || st.consecutive_crashes != 0) return 5;
  char *diag = NULL;
  if (suzu_core_diagnostics_json(core, &diag) != SUZU_OK || !diag || !strstr(diag, "\"trip\":\"none\"")) return 6;
  suzu_string_free(diag);
  suzu_core_destroy(core); /* 先投完事件再返回 */
  return g_events >= 1 ? 0 : 7;
}

static int child_disable_then_kill(void) {
  SuzuCore *core = make_core();
  if (!core) return 3;
  if (suzu_core_ai_set_enabled(core, false) != SUZU_OK) return 4;
  if (status_of(core).state != SUZU_AI_DISABLED) return 5;
  raise(SIGKILL);
  return 6;
}

static int child_enable_clean(void) {
  SuzuCore *core = make_core();
  if (!core) return 3;
  if (status_of(core).state != SUZU_AI_DISABLED) return 2; /* 开关跨进程保留 */
  suzu_core_ai_set_enabled(core, true);
  suzu_core_destroy(core);
  return 0;
}

/* ---------------------------------------------------------------- 父进程 */

static int check(int crashes, int tripped, const char *what) {
  expect_crashes = crashes;
  expect_tripped = tripped;
  int rc = run_child(child_check);
  if (rc != 0) {
    fprintf(stderr, "  child_check rc=%d\n", rc);
    return fail(what);
  }
  return 0;
}

int main(int argc, char **argv) {
  SuzuBuildInfo info;
  SUZU_STRUCT_INIT(SuzuBuildInfo, info);
  if (suzu_core_handshake(SUZU_CORE_ABI_VERSION, &info) != SUZU_OK) return fail("handshake");
  if (!info.has_ai) {
    printf("SKIP: 本构建不含推理核心\n");
    return 77;
  }
  if (argc < 2) return fail("usage: suzu_breaker_crash_test <scratch-dir>");
  snprintf(g_dir, sizeof g_dir, "%s", argv[1]);
  char cmd[4200];
  snprintf(cmd, sizeof cmd, "rm -rf '%s' && mkdir -p '%s'", g_dir, g_dir);
  if (system(cmd) != 0) return fail("prepare scratch dir");
  if (set_crash_guard(1)) return fail("enable crash guard");

  /* 干净退出、计划内退出：不计 */
  if (check(0, 0, "fresh start")) return 1;
  if (run_child(child_planned) != 0) return fail("planned exit child");
  if (check(0, 0, "planned exit is not a crash")) return 1;

  /* 连续三次崩溃：一次真实段错误，两次被杀 */
  if (run_child(child_segv) != -SIGSEGV) return fail("segv child did not segfault");
  if (check(1, 0, "segfault counted")) return 1;
  if (run_child(child_killed) != -SIGKILL) return fail("killed child");
  if (check(2, 0, "kill counted")) return 1;
  if (run_child(child_segv) != -SIGSEGV) return fail("segv child did not segfault");
  if (check(3, 1, "three crashes trip the breaker")) return 1;

  /* 熔断后 AI 关着，再崩溃也不计数 */
  if (run_child(child_segv) != -SIGSEGV) return fail("segv child did not segfault");
  if (check(3, 1, "crash while tripped is not counted")) return 1;

  /* 手动恢复 */
  if (run_child(child_reset) != 0) return fail("manual reset");
  if (check(0, 0, "reset persisted")) return 1;

  /* 用户关掉 AI 时的崩溃不计，开关跨进程保留 */
  if (run_child(child_disable_then_kill) != -SIGKILL) return fail("disable then kill");
  if (run_child(child_enable_clean) != 0) return fail("switch persisted");
  if (check(0, 0, "crash with AI off is not counted")) return 1;

  /* 关掉崩溃保护：已有的熔断解除，之后崩溃不计数 */
  for (int i = 0; i < 3; i++)
    if (run_child(child_segv) != -SIGSEGV) return fail("segv child did not segfault");
  if (check(3, 1, "tripped again before turning guard off")) return 1;
  if (set_crash_guard(0)) return fail("disable crash guard");
  if (check(0, 0, "guard off clears the trip")) return 1;
  if (run_child(child_segv) != -SIGSEGV) return fail("segv child did not segfault");
  if (run_child(child_segv) != -SIGSEGV) return fail("segv child did not segfault");
  if (run_child(child_segv) != -SIGSEGV) return fail("segv child did not segfault");
  if (check(0, 0, "crash with guard off is not counted")) return 1;

  snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
  (void)system(cmd);
  printf("breaker crash test passed\n");
  return 0;
}
