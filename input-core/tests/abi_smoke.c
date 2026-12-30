/* ABI 冒烟测试：用纯 C 调用 suzu_core.h 的全部生命周期函数。
 * 以 C99 + -Wpedantic -Werror 编译，头文件里混进 C++ 语法或扩展就会编译失败。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "suzu_core.h"

static int failures = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      fprintf(stderr, "%s:%d: 检查失败：%s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                       \
    }                                                                   \
  } while (0)

int main(void) {
  SuzuBuildInfo info;
  SuzuCoreConfig config;
  SuzuCore *core = NULL;
  SuzuSession *session = NULL;
  SuzuHostInfo host;
  SuzuHostContext ctx;
  SuzuAiStatus ai;
  const SuzuSnapshot *snap = NULL;
  char *json = NULL;

  /* 握手 */
  SUZU_STRUCT_INIT(SuzuBuildInfo, info);
  CHECK(suzu_core_handshake(SUZU_CORE_ABI_VERSION, &info) == SUZU_OK);
  CHECK(info.abi_version == SUZU_CORE_ABI_VERSION);
  CHECK(info.core_version != NULL && info.git_commit != NULL);
  CHECK(suzu_core_handshake(SUZU_CORE_ABI_VERSION + 1, NULL) == SUZU_E_ABI_MISMATCH);
  printf("core %s (%s), ai %d\n", info.core_version, info.git_commit, (int)info.has_ai);

  /* 核心与会话 */
  SUZU_STRUCT_INIT(SuzuCoreConfig, config);
  CHECK(suzu_core_create(&config, &core) == SUZU_E_INVALID_ARGUMENT); /* 缺目录 */
  CHECK(core == NULL);
  config.shared_data_dir = ".";
  config.user_data_dir = ".";
  config.app_name = "rime.suzu.test";
  CHECK(suzu_core_create(&config, &core) == SUZU_OK);
  CHECK(core != NULL);
  CHECK(suzu_session_create(core, &session) == SUZU_OK);

  SUZU_STRUCT_INIT(SuzuHostInfo, host);
  host.app_id = "com.apple.TextEdit";
  CHECK(suzu_session_activate(session, &host, &snap) == SUZU_OK);
  CHECK(snap != NULL);
  if (snap) {
    CHECK(snap->struct_size == sizeof(SuzuSnapshot));
    CHECK(snap->serial == 1);
    CHECK(snap->changed & SUZU_CHANGED_STATUS); /* 第一份快照全部算变化 */
    CHECK(snap->preedit != NULL && snap->preedit[0] == '\0');
    CHECK(snap->commit_text == NULL);
    CHECK(snap->candidate_count == 0 && snap->highlighted == -1);
  }
  suzu_snapshot_release(snap);

  CHECK(suzu_session_process_key(session, 'a', 0, &snap) == SUZU_OK);
  if (snap) {
    CHECK(snap->serial == 2);
    CHECK(!snap->handled);
    CHECK(snap->changed == 0); /* 状态没变 */
  }
  suzu_snapshot_release(snap);
  suzu_snapshot_release(NULL);

  SUZU_STRUCT_INIT(SuzuHostContext, ctx);
  ctx.text_before_cursor = "今天天气";
  ctx.source = SUZU_CONTEXT_AX;
  ctx.generation = 1;
  CHECK(suzu_session_set_host_context(session, &ctx) == SUZU_OK);

  SUZU_STRUCT_INIT(SuzuAiStatus, ai);
  CHECK(suzu_core_ai_get_status(core, &ai) == SUZU_OK);
  ai.struct_size = 4; /* 太小 */
  CHECK(suzu_core_ai_get_status(core, &ai) == SUZU_E_INVALID_ARGUMENT);

  CHECK(suzu_settings_read_json(NULL, &json) == SUZU_E_INVALID_ARGUMENT);
  CHECK(json == NULL);
  suzu_string_free(json);
  CHECK(suzu_core_reload_settings(NULL) == SUZU_E_INVALID_ARGUMENT);
  CHECK(suzu_core_reload_settings(core) == SUZU_OK);

  json = NULL;
  CHECK(suzu_sync_offline_create(NULL) == SUZU_E_INVALID_ARGUMENT);
  CHECK(suzu_sync_offline_begin(NULL, "{}", &json) == SUZU_E_INVALID_ARGUMENT);
  CHECK(suzu_sync_offline_advance(NULL, 1, "{}") == SUZU_E_INVALID_ARGUMENT);
  CHECK(suzu_sync_offline_parse_invite("", &json) == SUZU_E_VALIDATION);
  CHECK(json == NULL);

  CHECK(suzu_session_deactivate(session, &snap) == SUZU_OK);
  suzu_snapshot_release(snap);
  suzu_session_destroy(session);
  suzu_core_destroy(core);
  suzu_core_destroy(NULL);

  if (failures) {
    fprintf(stderr, "%d 项失败\n", failures);
    return EXIT_FAILURE;
  }
  printf("ABI 冒烟测试通过\n");
  return EXIT_SUCCESS;
}
