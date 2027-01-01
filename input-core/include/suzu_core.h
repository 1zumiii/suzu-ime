/*
 * suzu_core.h：Suzu Input Core 的窄 C ABI（ABI 版本 2）。
 *
 * 平台前端（macOS 的 Swift IMK、Windows 的服务进程）只通过本文件调用输入核心。
 * 核心用 C++ 实现，封装输入引擎、进程内推理、AI 熔断与配置读写。
 *
 * 约定
 *   - 纯 C：只有不透明句柄、平坦结构体、定宽整数、bool 和 UTF-8 字符串，不出现 C++ 类型。
 *   - 字符串一律 UTF-8，以 NUL 结尾。预编辑里的位置一律按 UTF-16 码元计（与 NSString、TSF 一致）。
 *   - 调用方传入的结构体首个字段是 struct_size，用 SUZU_STRUCT_INIT 初始化。
 *     核心按 struct_size 判断调用方认识哪些字段，以后只在结构体末尾追加字段。
 *   - 返回 SuzuStatus 的函数：SUZU_OK 表示成功，失败时输出参数保持为 NULL 或不变。
 *   - 所有权：
 *       SuzuSnapshot  由核心分配，只读，用 suzu_snapshot_release 释放，可跨线程读取与释放。
 *       char *        由核心分配的字符串（JSON 等），用 suzu_string_free 释放。
 *       const char *  出现在快照、构建信息和回调参数里的字符串归核心所有，调用方不释放，
 *                     有效期分别为快照释放前、进程生命期、回调返回前。
 *
 * 线程
 *   - SuzuCore 的函数可在任意线程调用，核心内部串行化对引擎和用户词库的访问。
 *   - 同一个 SuzuSession 同一时刻只能有一个线程调用（通常是前端主线程）。不同会话可以并发。
 *   - suzu_session_process_key 可能为 AI 重排同步等待，等待受配置的时限约束（默认 40/70 ms）。
 *     模型加载、下载和读取宿主上文从不在这条路径上等待。
 *   - 事件回调在核心的内部线程上触发，须尽快返回。回调里可以调用 suzu_core_*，
 *     不要调用 suzu_session_*（会话归前端线程所有）。
 */
#ifndef SUZU_CORE_H_
#define SUZU_CORE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h> /* SUZU_STRUCT_INIT 用到 memset */

#if defined(_WIN32)
#  if defined(SUZU_CORE_BUILDING)
#    define SUZU_CORE_API __declspec(dllexport)
#  else
#    define SUZU_CORE_API __declspec(dllimport)
#  endif
#else
#  define SUZU_CORE_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ 版本与握手 */

/* 主版本不同即不兼容。只在结构体末尾追加字段、追加函数或枚举值时不改版本。 */
#define SUZU_CORE_ABI_VERSION 2

#define SUZU_STRUCT_INIT(type, var) \
  do { memset(&(var), 0, sizeof(type)); (var).struct_size = (uint32_t)sizeof(type); } while (0)

typedef enum SuzuStatus {
  SUZU_OK = 0,
  SUZU_E_INVALID_ARGUMENT = 1, /* 空指针、struct_size 过小、下标越界等 */
  SUZU_E_ABI_MISMATCH = 2,     /* 握手时主版本不一致 */
  SUZU_E_NOT_READY = 3,        /* 核心正在部署或尚未初始化，稍后重试 */
  SUZU_E_NOT_FOUND = 4,        /* 方案、配置项或选项不存在 */
  SUZU_E_IO = 5,               /* 读写文件失败 */
  SUZU_E_VALIDATION = 6,       /* 设置校验未通过，详情见输出的错误 JSON */
  SUZU_E_NOT_IMPLEMENTED = 7,  /* 本构建尚未实现该接口 */
  SUZU_E_INTERNAL = 8          /* 其他内部错误，详情写入核心日志 */
} SuzuStatus;

typedef struct SuzuBuildInfo {
  uint32_t struct_size;
  uint32_t abi_version;          /* 核心实现的 SUZU_CORE_ABI_VERSION */
  const char *core_version;      /* 例如 "0.1.0" */
  const char *git_commit;        /* 构建时的 suzu-ime 提交，可能是 "unknown" */
  bool has_ai;                   /* 本构建链接了进程内推理核心（core/runtime） */
} SuzuBuildInfo;

/* 前端启动时先调用一次。client_abi_version 传 SUZU_CORE_ABI_VERSION。
 * 主版本一致时返回 SUZU_OK 并填写 out（out 可为 NULL），否则返回 SUZU_E_ABI_MISMATCH。
 * 不初始化任何东西，可在任意线程反复调用。 */
SUZU_CORE_API SuzuStatus suzu_core_handshake(uint32_t client_abi_version, SuzuBuildInfo *out);

/* 释放核心分配的字符串。NULL 无操作。 */
SUZU_CORE_API void suzu_string_free(char *s);

/* ------------------------------------------------------------------ 核心实例 */

typedef struct SuzuCore SuzuCore;
typedef struct SuzuSession SuzuSession;

typedef enum SuzuEventType {
  SUZU_EVENT_DEPLOY_STARTED = 1,
  SUZU_EVENT_DEPLOY_SUCCEEDED = 2,
  SUZU_EVENT_DEPLOY_FAILED = 3,      /* detail 为原因，可能为 NULL */
  SUZU_EVENT_AI_STATE_CHANGED = 4,   /* 用 suzu_core_ai_get_status 读取新状态 */
  SUZU_EVENT_SCHEMA_CHANGED = 5,     /* session 非空，detail 为 "方案 ID/方案名" */
  SUZU_EVENT_OPTION_CHANGED = 6,     /* session 非空，detail 为选项名，关闭时前缀 "!" */
  SUZU_EVENT_CANDIDATES_STALE = 7,   /* 上一键超时的模型结果已算完，候选可以重算。session 为 NULL，detail 为刷新令牌
                                        （十进制整数）。前端在主线程上对当前会话调用 SUZU_CMD_REFRESH，arg 为该令牌 */
  SUZU_EVENT_SYNC_SUCCEEDED = 8,
  SUZU_EVENT_SYNC_FAILED = 9
} SuzuEventType;

/* session 为 NULL 表示与具体会话无关的事件。detail 只在回调返回前有效。 */
typedef void (*SuzuEventCallback)(void *user_data, SuzuEventType type,
                                  SuzuSession *session, const char *detail);

typedef struct SuzuCoreConfig {
  uint32_t struct_size;
  const char *shared_data_dir;   /* 随应用发布的只读数据（方案、词典），必填 */
  const char *user_data_dir;     /* 用户目录（补丁、用户词库），必填 */
  const char *log_dir;           /* 日志目录，NULL 时用 user_data_dir 下的默认位置 */
  const char *state_dir;         /* 熔断计数等需要跨进程保留的状态，NULL 时同 user_data_dir */
  const char *app_name;          /* 写入 Rime traits，例如 "rime.suzu" */
  const char *distribution_name; /* 例如 "Suzu" */
  const char *distribution_code_name;
  const char *distribution_version;
  SuzuEventCallback event_callback; /* 可为 NULL */
  void *event_user_data;
} SuzuCoreConfig;

/* 创建核心：初始化 Rime、读入熔断状态并在后台开始部署检查，不等待部署完成。
 * 一个进程只应创建一个核心。部署完成前创建的会话可以使用，按键会返回未处理。 */
SUZU_CORE_API SuzuStatus suzu_core_create(const SuzuCoreConfig *config, SuzuCore **out_core);

/* 正常退出：停止推理线程，结束 Rime，并记为“干净退出”（不计入崩溃熔断）。NULL 无操作。
 * 调用前须先销毁全部会话。 */
SUZU_CORE_API void suzu_core_destroy(SuzuCore *core);

/* 计划内退出（升级、用户退出）但来不及走 suzu_core_destroy 时调用，例如 SIGTERM 处理函数里。
 * 只写入一个预先打开的状态文件，异步信号安全，不释放任何资源。 */
SUZU_CORE_API void suzu_core_mark_planned_exit(SuzuCore *core);

/* ------------------------------------------------------------------ 部署 */

typedef enum SuzuDeployState {
  SUZU_DEPLOY_IDLE = 0,       /* 没有在部署，上一次部署成功或从未部署 */
  SUZU_DEPLOY_RUNNING = 1,
  SUZU_DEPLOY_FAILED = 2      /* 上一次部署失败，仍在使用上一套可用配置 */
} SuzuDeployState;

/* 在后台重新读入配置与词库，立即返回。
 * 平时不必调用：用过的文件变了，核心会自己在后台换上，并发 detail 为 "auto" 的 SUZU_EVENT_DEPLOY_SUCCEEDED；
 * 新配置有误时继续用原来的，发 SUZU_EVENT_DEPLOY_FAILED，detail 为文件、行号与原因。
 * full_check 不再起作用。 */
SUZU_CORE_API SuzuStatus suzu_core_deploy(SuzuCore *core, bool full_check);
/* 显式重建词库索引。日常配置更新仍用 suzu_core_deploy，结果沿用部署事件。 */
SUZU_CORE_API SuzuStatus suzu_core_rebuild_index(SuzuCore *core);
/* 预建词库索引：安装程序换上新版之前，在单独的进程里调用，不需要 SuzuCore。
 * shared_dir 是新版现在所在的共享目录，installed_dir 是它装好后的位置。只写索引文件，不动用户的设置与词库；
 * 与正在运行的旧版互不影响。失败时照常安装，首次启动再建。 */
SUZU_CORE_API SuzuStatus suzu_prebuild_index(const char *user_dir, const char *shared_dir, const char *installed_dir);
SUZU_CORE_API SuzuDeployState suzu_core_deploy_state(SuzuCore *core);

/* 同步用户词库与用户数据（对应“同步”菜单）。SUZU_OK 只表示已启动，
 * 最终结果通过 SUZU_EVENT_SYNC_SUCCEEDED / SUZU_EVENT_SYNC_FAILED 通知。 */
SUZU_CORE_API SuzuStatus suzu_core_sync_user_data(SuzuCore *core);

/* Rime 是否处在维护期（部署或同步用户词库正在后台运行）。维护期内按键没有候选。
 * 同步不会改变 suzu_core_deploy_state，要知道同步何时结束请用这个函数。 */
SUZU_CORE_API bool suzu_core_is_maintaining(SuzuCore *core);

/* 读取已部署配置里的一个节点，以 JSON 输出（标量、数组或对象）。
 * config_id 例如 "suzu"（前端外观等），key 为 Rime 路径，例如 "style/candidate_list_layout"。
 * key 为 NULL 或空串时输出整个配置。节点不存在返回 SUZU_E_NOT_FOUND。 */
SUZU_CORE_API SuzuStatus suzu_core_config_get_json(SuzuCore *core, const char *config_id,
                                                   const char *key, char **out_json);

/* 已部署的方案列表，JSON 数组：[{"id": "...", "name": "..."}]。 */
SUZU_CORE_API SuzuStatus suzu_core_schema_list_json(SuzuCore *core, char **out_json);

/* ------------------------------------------------------------------ AI 状态与熔断 */

typedef enum SuzuAiState {
  SUZU_AI_DISABLED = 0,   /* 用户关闭了 AI，或本构建不含推理核心 */
  SUZU_AI_NO_MODEL = 1,   /* 未配置模型、文件缺失或加载失败 */
  SUZU_AI_LOADING = 2,
  SUZU_AI_READY = 3,
  SUZU_AI_TRIPPED = 4,    /* 已熔断：停发模型请求，按纯 Rime 输入，原因见 trip_reason */
  SUZU_AI_BUSY = 5        /* 机器忙：暂停模型请求，模型仍在内存里，到 busy_until_unix_ms 后自动试探恢复 */
} SuzuAiState;

typedef enum SuzuTripReason {
  SUZU_TRIP_NONE = 0,
  SUZU_TRIP_CRASHES = 1,  /* AI 开着时连续多次未干净退出。手动恢复或换新构建才解除 */
  SUZU_TRIP_STALLED = 2   /* 推理任务长时间没有进展，疑似卡死。任务退出后自动恢复，不退出则保持到进程结束 */
} SuzuTripReason;

typedef struct SuzuAiStatus {
  uint32_t struct_size;
  int32_t state;                  /* SuzuAiState */
  int32_t trip_reason;            /* SuzuTripReason，未熔断时为 SUZU_TRIP_NONE */
  uint32_t consecutive_crashes;
  uint32_t consecutive_timeouts;
  int64_t tripped_at_unix_ms;     /* 熔断时刻，未熔断时为 0 */
  int64_t busy_until_unix_ms;     /* state 为 SUZU_AI_BUSY 时暂停到何时，否则为 0 */
} SuzuAiStatus;

/* 调用方先用 SUZU_STRUCT_INIT 初始化 out。 */
SUZU_CORE_API SuzuStatus suzu_core_ai_get_status(SuzuCore *core, SuzuAiStatus *out);

/* 用户开关 AI。关闭时不加载模型，已加载的按配置卸载。 */
SUZU_CORE_API SuzuStatus suzu_core_ai_set_enabled(SuzuCore *core, bool enabled);

/* 手动恢复：清零熔断计数并重新允许模型请求。 */
SUZU_CORE_API SuzuStatus suzu_core_ai_reset_breaker(SuzuCore *core);

/* 诊断信息 JSON（推理统计、跳过原因、熔断记录等，只含数字与状态，不含输入内容）。 */
SUZU_CORE_API SuzuStatus suzu_core_diagnostics_json(SuzuCore *core, char **out_json);

/* ------------------------------------------------------------------ 会话与快照 */

typedef struct SuzuCandidate {
  const char *text;
  const char *comment;   /* 无注释时为 NULL */
  const char *label;     /* 选词标签，例如 "1"，无标签时为 NULL */
  uint32_t flags;        /* 预留，ABI 1 恒为 0 */
} SuzuCandidate;

/* 快照相对上一份快照的变化，前端据此跳过不必要的重绘。 */
enum {
  SUZU_CHANGED_PREEDIT = 1u << 0,
  SUZU_CHANGED_CANDIDATES = 1u << 1,  /* 候选、高亮或页码 */
  SUZU_CHANGED_STATUS = 1u << 2,      /* 方案、选项或 AI 状态 */
  SUZU_CHANGED_COMMIT = 1u << 3       /* 本次有上屏文字 */
};

/* 一次调用后的完整、不可变的界面状态与待执行动作。前端按以下顺序处理：
 *   1. commit_text 非空：向宿主上屏这段文字。
 *   2. 更新宿主里的预编辑：preedit 为空串时清除。
 *   3. candidate_count 为 0 时收起候选窗，否则按快照绘制。
 * handled 为 false 时把原按键交还宿主。 */
typedef struct SuzuSnapshot {
  uint32_t struct_size;
  uint64_t serial;                 /* 会话内单调递增 */
  uint32_t changed;                /* SUZU_CHANGED_* 的组合 */
  bool handled;                    /* 按键是否被输入法消费 */

  const char *commit_text;         /* 本次要上屏的文字，没有时为 NULL */

  /* 预编辑（嵌入宿主的标记文字），位置按 UTF-16 码元计 */
  const char *preedit;             /* 没有组合时为 ""，不为 NULL */
  int32_t preedit_caret;
  int32_t preedit_sel_start;       /* 已转换部分与未转换部分的分界，供高亮 */
  int32_t preedit_sel_end;
  const char *commit_preview;      /* 选中候选上屏后的样子，没有时为 NULL */

  /* 当前页候选 */
  const SuzuCandidate *candidates;
  uint32_t candidate_count;
  int32_t highlighted;             /* 当前页内的高亮下标，没有候选时为 -1 */
  uint32_t page_size;
  uint32_t page_no;                /* 从 0 起 */
  bool is_last_page;

  /* 状态 */
  const char *schema_id;           /* 未就绪时为 "" */
  const char *schema_name;
  bool composing;
  bool ascii_mode;
  bool full_shape;
  bool simplified;
  bool ascii_punct;
  int32_t ai_state;                /* SuzuAiState */
  const char *raw_input;           /* Rime 原始输入，用于把可映射的预编辑位置换算成字节；可能为 NULL */
  uint64_t page_token;             /* 本页候选的身份，交给 suzu_session_page_command；旧引擎恒为 0 */
  uint64_t commit_id;              /* commit_text 的提交号，交给 suzu_session_commit_result；没有上屏或旧引擎时为 0 */
} SuzuSnapshot;

/* 释放快照。NULL 无操作。每份快照只释放一次。 */
SUZU_CORE_API void suzu_snapshot_release(const SuzuSnapshot *snapshot);

/* 每个宿主输入会话（macOS 上每个 IMKInputController）创建一个。 */
SUZU_CORE_API SuzuStatus suzu_session_create(SuzuCore *core, SuzuSession **out_session);
SUZU_CORE_API void suzu_session_destroy(SuzuSession *session);

typedef struct SuzuHostInfo {
  uint32_t struct_size;
  const char *app_id;     /* macOS 为宿主的 bundle ID，用于按应用的选项（例如默认英文） */
  bool secure_input;      /* 密码框或安全输入：不读上文、不发模型请求、不记录 */
} SuzuHostInfo;

/* 输入框获得焦点。返回的快照带有按应用调整后的状态。 */
SUZU_CORE_API SuzuStatus suzu_session_activate(SuzuSession *session, const SuzuHostInfo *host,
                                               const SuzuSnapshot **out_snapshot);

/* 输入框失去焦点。未完成的组合按配置上屏或清除，结果在快照的 commit_text 里。 */
SUZU_CORE_API SuzuStatus suzu_session_deactivate(SuzuSession *session,
                                                 const SuzuSnapshot **out_snapshot);

/* 按键。keycode 与 modifiers 用 Rime（X11 keysym）的编码，modifiers 含 Rime 的
 * kReleaseMask 等位。平台键码到 keysym 的转换由前端完成。 */
SUZU_CORE_API SuzuStatus suzu_session_process_key(SuzuSession *session, int32_t keycode,
                                                  int32_t modifiers,
                                                  const SuzuSnapshot **out_snapshot);

typedef enum SuzuCommand {
  SUZU_CMD_SELECT = 1,               /* arg：当前页内下标，选词（鼠标点击等） */
  SUZU_CMD_HIGHLIGHT = 2,            /* arg：当前页内下标，只移动高亮（鼠标悬停） */
  SUZU_CMD_FORGET = 3,               /* arg：当前页内下标，删除用户词 */
  SUZU_CMD_PAGE_UP = 4,
  SUZU_CMD_PAGE_DOWN = 5,
  SUZU_CMD_COMMIT_COMPOSITION = 6,   /* 上屏当前组合 */
  SUZU_CMD_CLEAR_COMPOSITION = 7,
  SUZU_CMD_SET_CARET = 8,            /* arg：输入串内的位置（字节，按 Rime 的 caret_pos） */
  SUZU_CMD_REFRESH = 9,              /* arg：SUZU_EVENT_CANDIDATES_STALE 的令牌。按原输入重算候选；令牌过期、超出时限、
                                        用户已翻页、移动高亮、移动光标或部分选词时不重算，快照的 handled 为 false */
  SUZU_CMD_KEY_LATE = 11,            /* arg：紧接着的那个按键从按下到现在已过了多少毫秒，在 process_key 之前调用。按键已经排队时，
                                        核心先不等模型，手停下来后发 SUZU_EVENT_CANDIDATES_STALE 补排。不调用则每个按键都等模型 */
  SUZU_CMD_HOST_EDIT = 10            /* arg：SUZU_HOST_EDIT_ARG(SuzuHostEdit, 次数)。宿主里发生了组字之外的编辑（按键没交给核心，
                                        或前端看到了选区、点击等核心看不到的变化）。核心按它维护会话历史，并让宿主快照作废到
                                        前端推来新快照为止。连续的同类编辑合成一条，只在最后预热一次 */
} SuzuCommand;

typedef enum SuzuHostEdit {
  SUZU_HOST_EDIT_BACKSPACE = 1,      /* 不带修饰键的退格，前端确认选区已收拢 */
  SUZU_HOST_EDIT_DELETE = 2,         /* 不带修饰键的向后删除，前端确认选区已收拢 */
  SUZU_HOST_EDIT_OTHER = 3,          /* 其余编辑或光标移动：选区非空时的删除、点击、导航、撤销、粘贴等，无法推算 */
  SUZU_HOST_EDIT_WORD = 4            /* 带修饰键往前删（一个词或删到行首），前端确认选区已收拢。会话历史按 OTHER 作废，
                                        光标前那次上屏的学习撤回。旧核心不认，返回 SUZU_E_INVALID_ARGUMENT，改报 OTHER */
} SuzuHostEdit;

/* SUZU_CMD_HOST_EDIT 的参数：低 8 位是 SuzuHostEdit，往上是次数减一，次数 1 至 SUZU_HOST_EDIT_MAX_REPEAT。 */
#define SUZU_HOST_EDIT_MAX_REPEAT 64
#define SUZU_HOST_EDIT_ARG(kind, count) ((int32_t)(kind) | (((int32_t)(count) - 1) << 8))

/* 非按键的操作，参数含义见 SuzuCommand。 */
SUZU_CORE_API SuzuStatus suzu_session_command(SuzuSession *session, int32_t command,
                                              int32_t arg, const SuzuSnapshot **out_snapshot);

/* 带页令牌的 SUZU_CMD_SELECT、SUZU_CMD_HIGHLIGHT、SUZU_CMD_FORGET：page_token 取自用户看到的那份快照。候选已经换过时
 * 不执行，快照的 handled 为 false。旧引擎没有令牌，按当前页执行。其余命令返回 SUZU_E_INVALID_ARGUMENT。 */
SUZU_CORE_API SuzuStatus suzu_session_page_command(SuzuSession *session, int32_t command, uint64_t page_token,
                                                   int32_t index, const SuzuSnapshot **out_snapshot);

/* 回报 commit_text 是否真的进了宿主。ok 为 false 时核心撤回这次学习。不回报时，会话的下一次操作视为成功。
 * 不认识或已经结清的提交号忽略。 */
SUZU_CORE_API SuzuStatus suzu_session_commit_result(SuzuSession *session, uint64_t commit_id, bool ok);

/* 不改变状态，只取当前快照（例如重绘）。 */
SUZU_CORE_API SuzuStatus suzu_session_snapshot(SuzuSession *session,
                                               const SuzuSnapshot **out_snapshot);

SUZU_CORE_API SuzuStatus suzu_session_set_option(SuzuSession *session, const char *option,
                                                 bool value, const SuzuSnapshot **out_snapshot);
SUZU_CORE_API SuzuStatus suzu_session_get_option(SuzuSession *session, const char *option,
                                                 bool *out_value);
SUZU_CORE_API SuzuStatus suzu_session_select_schema(SuzuSession *session, const char *schema_id,
                                                    const SuzuSnapshot **out_snapshot);

/* 光标换词：光标点到已输入的文字上时列出可替换的同音词。text 为光标附近的文字（UTF-8），cursor 为光标在其中的位置
 * （字数，按 Unicode 码位，从 0 起）。在词典里找光标处开始和跨过光标的 1～4 字各段的同音词，用模型给替换后的整句打分，
 * 按比原文高多少排序。结果写成多行文本，每行“起点\t终点\t分差\t替换成的词”，起点、终点为相对 text 的字数，
 * 无法打分时分差为 "-"；没有可列的写空串。用 suzu_string_free 释放。
 * 只用推理引擎、不碰会话，可在任意线程调用；耗时可达数百毫秒，不要在界面线程上调用。新的请求或
 * suzu_core_cursor_swap_cancel 会让进行中的请求尽快返回 SUZU_E_NOT_READY。没有推理引擎的构建返回 SUZU_E_NOT_IMPLEMENTED */
SUZU_CORE_API SuzuStatus suzu_core_cursor_swap(SuzuCore *core, const char *text, int32_t cursor, char **out_lines);
SUZU_CORE_API void suzu_core_cursor_swap_cancel(SuzuCore *core);

typedef enum SuzuContextSource {
  SUZU_CONTEXT_NONE = 0,   /* 读不到，核心回落到 Rime 的上屏历史 */
  SUZU_CONTEXT_AX = 1,     /* macOS 辅助功能接口 */
  SUZU_CONTEXT_UIA = 2,    /* Windows UI Automation */
  SUZU_CONTEXT_TSF = 3     /* Windows TSF 文本存储 */
} SuzuContextSource;

typedef struct SuzuHostContext {
  uint32_t struct_size;
  const char *text_before_cursor; /* 光标前文字，可截短，source 为 NONE 时忽略 */
  int32_t source;                 /* SuzuContextSource */
  uint64_t generation;            /* 前端递增的序号，核心丢弃比已收到的更旧的上文 */
} SuzuHostContext;

/* 前端在自己的后台线程读到宿主上文后推给核心（这是唯一允许不在会话线程上调用的
 * suzu_session_* 函数），立即返回，不等待推理。核心用它做 AI 上文和预解码。 */
SUZU_CORE_API SuzuStatus suzu_session_set_host_context(SuzuSession *session,
                                                       const SuzuHostContext *context);

/* ------------------------------------------------------------------ 设置（不需要核心实例） */

/* 设置函数只读写 user_data_dir 里的 Suzu 设置覆盖文件，不启动 Rime，
 * 独立的设置 App 和过渡期的设置页都直接调用。写入后业务层自动热重载，无需重新部署。 */

/* 字段定义 JSON：每个字段的键、类型、默认值、取值范围与说明。 */
SUZU_CORE_API SuzuStatus suzu_settings_describe_json(char **out_json);

/* 同上，另外列出两个目录里装有的码表方案（tables 下的 *.schema.yaml）。这一项的取值是字符串，在 values 里，与 options 一一对应。 */
SUZU_CORE_API SuzuStatus suzu_settings_describe_all_json(const char *user_data_dir, const char *shared_data_dir, char **out_json);

/* 当前取值 JSON：{"键": 值}，未写过的字段给默认值。 */
SUZU_CORE_API SuzuStatus suzu_settings_read_json(const char *user_data_dir, char **out_json);

/* 按 changes_json（{"键": 值}）校验并写入覆盖文件，值为 null 表示恢复该项默认值（显式写入默认值以覆盖
 * 上次部署编进方案的旧值，避免热更新模式下回落到旧编译值），未出现的键保持原样。
 * 校验失败返回 SUZU_E_VALIDATION，out_errors_json 为 {"键": "原因"}，此时不写入任何字段。
 * out_errors_json 可为 NULL。 */
SUZU_CORE_API SuzuStatus suzu_settings_write_json(const char *user_data_dir,
                                                  const char *changes_json,
                                                  char **out_errors_json);

/* 通知核心设置文件已更新（例如跨进程设置 App 写入 suzu_settings.yaml 后）：
 * 业务层组件在下一次按键时立即重读覆盖文件并清缓存，不触发 Rime 重新部署。 */
SUZU_CORE_API SuzuStatus suzu_core_reload_settings(SuzuCore *core);

/* ------------------------------------------------------------------ 组合推理（Pleroma 预览，不需要核心实例） */

/* 两个模型按权重组合打分。模型库是用户目录下 pleroma/library.json 列出的模型（核心不内置模型名单），
 * 选择写在用户目录的 suzu_pleroma.yaml，输入法热更新：改模型或权重后不用重新部署。关闭时与单模型完全相同。
 * 输出 JSON 都由 suzu_string_free 释放。 */

/* 模型库：{"dir", "models": [{id, title, note, file, vocab, model_path, vocab_path, available}],
 * "presets": [{title, a, b, weight_a}], "error"（可选）} */
SUZU_CORE_API SuzuStatus suzu_pleroma_library_json(const char *user_data_dir, char **out_json);
/* 当前选择：{"enabled", "id_a", "id_b", "weight_a", "schedule", "model_a", "model_b", "status"（输入法写的加载状态，可选），
 * "preset"（与当前组合一致的预设的语义名，自定义组合时为空串），
 * "load"（实际要加载的模型 {fused, model, vocab, model_b, vocab_b, weight_a, schedule}，关闭或文件不全时为 null）} */
SUZU_CORE_API SuzuStatus suzu_pleroma_read_json(const char *user_data_dir, char **out_json);
/* 写选择：changes_json 为 {"enabled": bool, "id_a": id, "id_b": id, "weight_a": 0~1, "schedule": 0~2} 的任意子集。
 * 校验失败返回 SUZU_E_VALIDATION，out_errors_json 为 {"键": "原因"}，不写文件。out_errors_json 可为 NULL。 */
SUZU_CORE_API SuzuStatus suzu_pleroma_write_json(const char *user_data_dir, const char *changes_json,
                                                 char **out_errors_json);
/* 删除模型库里一个模型的文件（清单不动，之后显示为未下载）；词表只在没有别的模型共用时才删。
 * 正在使用返回 SUZU_E_VALIDATION，没有这个模型返回 SUZU_E_NOT_FOUND，删不掉返回 SUZU_E_IO；
 * 失败时 out_errors_json 为 {"_": 原因}（可为 NULL）。 */
SUZU_CORE_API SuzuStatus suzu_pleroma_remove_json(const char *user_data_dir, const char *model_id,
                                                  char **out_errors_json);

/* 同上三个函数，多两个参数（都可为 NULL 或空串）：
 *   catalog_path：随安装包发的名录 pleroma.json；为空时读用户目录下的 pleroma/library.json。
 *   models_dir：“模型”页的下载目录。里面已有 SHA-256 一致的同一文件时直接引用，不重复下载。
 * 名录字段：模型 {id, title, note, role, file, vocab, repo, revision, sha256, size,
 *   vocab_remote（远端词表文件名，缺省 file + ".vocab.txt"）, vocab_sha256, vocab_size, requires（所需特性）}，
 *   推荐组合 {id（稳定标识）, name（显示名）, title, a, b, weight_a}。requires 里有本核心不支持的特性的模型不列出。
 * library 输出另有 "capabilities"（本核心支持的特性）、模型的 "owned"（false：引用的是“模型”页下载的文件，
 * 删除要去那边）。删除时只删 pleroma/ 目录里的文件。 */
SUZU_CORE_API SuzuStatus suzu_pleroma_library_json_ex(const char *user_data_dir, const char *catalog_path,
                                                      const char *models_dir, char **out_json);
SUZU_CORE_API SuzuStatus suzu_pleroma_read_json_ex(const char *user_data_dir, const char *catalog_path,
                                                   const char *models_dir, char **out_json);
SUZU_CORE_API SuzuStatus suzu_pleroma_write_json_ex(const char *user_data_dir, const char *catalog_path,
                                                    const char *models_dir, const char *changes_json,
                                                    char **out_errors_json);
SUZU_CORE_API SuzuStatus suzu_pleroma_remove_json_ex(const char *user_data_dir, const char *catalog_path,
                                                     const char *models_dir, const char *model_id,
                                                     char **out_errors_json);
/* Returns 1 if an enabled Pleroma selection references this file. */
SUZU_CORE_API int suzu_pleroma_references(const char *user_data_dir, const char *path);

/* ------------------------------------------------------------------ 用户导入词库（不需要核心实例） */

/* 外部词库文件（Rime dict.yaml、TXT、搜狗 SCEL）转成内部格式。shared_data_dir 是内置方案目录，
 * user_data_dir 是用户目录，两者分开传，不互相推导。修改类函数会按启用状态重新合并下一份词库，
 * 调用方随后请求部署；输入法进程部署时装上新词库，验证通过才切换，失败保留上一份。
 * 输出 JSON 都由 suzu_string_free 释放。 */

/* 解析并暂存，返回报告（token、条数、读音来源、低置信度、能力限制、与主词库重复数、样例）。
 * 文件无法解析返回 SUZU_E_VALIDATION，out_json 为 {"error": 原因}。 */
SUZU_CORE_API SuzuStatus suzu_dicts_preview_json(const char *user_data_dir, const char *shared_data_dir,
                                                 const char *file_path, char **out_json);
/* 确认导入暂存的词库。options_json：{"name": 名称, "mode": "supplement"|"common"|"source", "enabled": bool,
 * "pending": "skip"|"include", "id": 固定 id}。pending 决定待确认读音的词条先跳过还是按推断读音一起导入。source 按文件里的权重合并（内置附加词库用）；给了 id 就用它，已有同 id 的词库会被替换。 */
SUZU_CORE_API SuzuStatus suzu_dicts_commit_json(const char *user_data_dir, const char *shared_data_dir,
                                                const char *token, const char *options_json, char **out_json);
/* 已导入的词库与最近一次构建状态 */
SUZU_CORE_API SuzuStatus suzu_dicts_list_json(const char *user_data_dir, char **out_json);
/* 修改一个词库：{"enabled": bool, "mode": ..., "pending": ..., "name": ..., "delete": true}；{} 只重新合并 */
SUZU_CORE_API SuzuStatus suzu_dicts_update_json(const char *user_data_dir, const char *shared_data_dir,
                                                const char *dict_id, const char *changes_json, char **out_json);
/* 查看词条。scope 为词库 id 或 "staging/<token>"；filter 为 low（待确认读音）、limited、no_reading 或 all；
 * query 可为 NULL，非空时只返回词或读音里包含它的 */
SUZU_CORE_API SuzuStatus suzu_dicts_entries_json(const char *user_data_dir, const char *scope, const char *filter,
                                                 const char *query, int32_t offset, int32_t limit, char **out_json);
/* 修正一条词的读音，修正后不再算待确认。新读音不合法返回 SUZU_E_VALIDATION。
 * 不重新合并：改完一批后用 suzu_dicts_update_json(id, "{}") 合并一次 */
SUZU_CORE_API SuzuStatus suzu_dicts_set_reading_json(const char *user_data_dir, const char *shared_data_dir,
                                                     const char *scope, const char *word, const char *old_reading,
                                                     const char *new_reading, char **out_json);

/* ------------------------------------------------------------------ 桌面端主词库更新（不需要核心实例） */

/* 主词库的状态：{"pack": 包名, "commit": 正在用的提交, "bundled_commit": 安装包自带的提交, "downloaded": bool} */
SUZU_CORE_API SuzuStatus suzu_dict_pack_status_json(const char *user_data_dir, const char *shared_data_dir,
                                                    char **out_json);
/* 把解压好的词库包（目录里只有 cn_dicts_<包名>/ 与可选的 cn_dicts_<包名>_cell/）换进用户目录，盖住内置主词库，
 * 并按新主词库重新合并用户导入词库。成功返回新状态，调用方随后请求部署；失败返回 {"error": 原因}，原文件不动。
 * 安装包升级换了内置词库后，输入法部署前会删掉下载的这份。 */
SUZU_CORE_API SuzuStatus suzu_dict_pack_install_json(const char *user_data_dir, const char *shared_data_dir,
                                                     const char *staging_dir, char **out_json);

/* ------------------------------------------------------------------ 共享模型管理与迁移（ABI v1 追加） */

/* 解析 models.json 名录并结合本地 models_dir/user_data_dir 返回模型状态 JSON。 */
SUZU_CORE_API SuzuStatus suzu_models_catalog_json(const char *catalog_path,
                                                  const char *models_dir,
                                                  const char *user_data_dir,
                                                  char **out_json);

/* 校验暂存模型（及可选词表）的大小与 SHA-256，通过后原子安装到 models_dir。
 * 校验失败返回 SUZU_E_VALIDATION，out_error_json 说明原因（可为 NULL）。 */
SUZU_CORE_API SuzuStatus suzu_models_install_staged(const char *catalog_path,
                                                    const char *model_id,
                                                    const char *staged_model_path,
                                                    const char *staged_vocab_path,
                                                    const char *models_dir,
                                                    const char *user_data_dir,
                                                    char **out_error_json);

/* 切换激活模型并原子记录状态。 */
SUZU_CORE_API SuzuStatus suzu_models_activate(const char *catalog_path,
                                              const char *model_id,
                                              const char *models_dir,
                                              const char *user_data_dir,
                                              char **out_error_json);

/* 删除一个已下载模型的文件与词表。正在使用的模型返回 SUZU_E_VALIDATION，out_error_json 说明原因（可为 NULL）。 */
SUZU_CORE_API SuzuStatus suzu_models_remove(const char *catalog_path,
                                            const char *model_id,
                                            const char *models_dir,
                                            const char *user_data_dir,
                                            char **out_error_json);

/* 扫描小狼毫/鼠须管源目录生成只读导入预览 JSON，绝不修改源目录。 */
SUZU_CORE_API SuzuStatus suzu_migration_preview_json(const char *source_dir,
                                                     const char *target_user_dir,
                                                     const char *target_models_dir,
                                                     char **out_json);

/* 从源目录只读复制到暂存目录再合并到目标目录，失败时回滚。绝不修改源目录。 */
SUZU_CORE_API SuzuStatus suzu_migration_execute_json(const char *source_dir,
                                                     const char *target_user_dir,
                                                     const char *target_models_dir,
                                                     const char *staging_dir,
                                                     const char *options_json,
                                                     char **out_result_json);

/* 校验并预览造词工坊规则 YAML（suzu_variants.yaml），返回 JSON（含 ok、errors、warnings、previews、stats）。
 * 界面与核心共用同一套校验与预览结果；结果字符串由 suzu_string_free 释放。 */
SUZU_CORE_API SuzuStatus suzu_formula_validate_json(const char *yaml_utf8, char **out_json);

/* ------------------------------------------------------------------ 用户词库误删词恢复（ABI v1 追加） */

/* 查询用户词库里仍保留删除标记（commits < 0）的词条。
 * 必须由持有词库的进程通过 SuzuCore 调用，复用进程内已打开的 userdb 与缓存，不另开 LevelDB。
 * query 为搜索词（可为 NULL 或空串），按词条文本或拼音/编码匹配（忽略大小写，兼容空格分隔与连续拼音）。
 * offset / limit 分页（limit <= 0 时默认 200，上限 1000）。
 * 返回 JSON：{"entries": [{"dict", "code", "raw_code", "text"}], "total", "all_total", "offset", "limit",
 *   "dicts": [{"name", "readonly", "deleted_count"}], "readonly"}。
 * 部署/同步期间返回 SUZU_E_NOT_READY。结果由 suzu_string_free 释放。 */
SUZU_CORE_API SuzuStatus suzu_core_deleted_words_list_json(SuzuCore *core, const char *query,
                                                           int32_t offset, int32_t limit,
                                                           char **out_json);

/* 按词库 + 编码 + 文本精确恢复一条已删除的用户词条。
 * raw_code 传列表返回的 raw_code（兼容传入去掉尾空格的 code）。
 * 重复恢复（当前 commits >= 0）幂等返回 SUZU_OK 与 {"restored": true, "already_restored": true, ...}。
 * 只读或写入失败返回 SUZU_E_IO（写入异常时尽量回滚原值），并在 out_json 返回 {"restored": false, "error": ..., "readonly": bool}。
 * 部署/同步期间返回 SUZU_E_NOT_READY；记录不存在返回 SUZU_E_NOT_FOUND。结果由 suzu_string_free 释放。 */
SUZU_CORE_API SuzuStatus suzu_core_deleted_word_restore_json(SuzuCore *core, const char *dict_name,
                                                             const char *raw_code, const char *text,
                                                             char **out_json);

/* ------------------------------------------------------------------ 动态个人词汇（ABI v1 追加） */

/* 连续上屏的几段拼成的短语，只存在本机。日期写成 20261224 这样的整数，取最近一次学到的那天。 */
typedef enum SuzuPhraseSort {
    SUZU_PHRASE_SORT_RECENT = 0,   /* 最近学到的在前 */
    SUZU_PHRASE_SORT_COUNT = 1     /* 次数多的在前 */
} SuzuPhraseSort;

typedef struct SuzuPhraseFilter {
    uint32_t struct_size;
    const char *query;             /* 文字或拼音；空串与 NULL 不筛 */
    int32_t day_from, day_to;      /* 含两端；0 为不限。不知道日期的算作第 0 天 */
    int32_t sort;                  /* SuzuPhraseSort；有 query 时先按匹配程度排 */
} SuzuPhraseFilter;

/* filter 为 NULL 时列出全部，分页同 suzu_core_deleted_words_list_json。返回 JSON：
 * {"entries": [{"code", "pinyin", "text", "count", "day"}], "days": [{"day", "count"}],
 *  "activity": [{"day", "count"}], "total", "all_total"}。
 * code 供删除时传回，pinyin 用于显示；days 是符合 query 的每天有几条，不受日期范围影响，新的在前。
 * activity 是每天学了多少次，不受筛选影响，词后来被清理掉的也算，旧的在前。
 * 引擎还没准备好时返回 SUZU_E_NOT_READY。结果由 suzu_string_free 释放。 */
SUZU_CORE_API SuzuStatus suzu_core_phrases_list_json(SuzuCore *core, const SuzuPhraseFilter *filter,
                                                     int32_t offset, int32_t limit, char **out_json);

/* 删除若干条，以后拼到也不再学。items 每行一条“code<Tab>text”，已经没有的跳过。
 * out_removed 可为 NULL。写不进磁盘返回 SUZU_E_IO，本次运行里已经生效。 */
SUZU_CORE_API SuzuStatus suzu_core_phrases_remove(SuzuCore *core, const char *items, int32_t *out_removed);

/* 删除符合 filter 的全部，keep 里的除外（格式同 items，可为 NULL）。用于全选。 */
SUZU_CORE_API SuzuStatus suzu_core_phrases_remove_matching(SuzuCore *core, const SuzuPhraseFilter *filter,
                                                           const char *keep, int32_t *out_removed);

/* 全部清空，连同删除过的记录，之后重新学起。 */
SUZU_CORE_API SuzuStatus suzu_core_phrases_clear(SuzuCore *core);

/* ------------------------------------------------------------------ 设备同步（ime-201，ABI v1 追加） */

/* 已配对的设备之间经蓝牙同步：词频（Rime 用户词典）双向合并；配置从主机单向整份覆盖连接方。
 * 主机和连接方在配对时由发起方选定，之后不变（要换就重新配对）。
 * 首次配对时两端显示同一个 6 位短码，用户在两端都确认后才互相信任；之后只与信任列表里的设备同步，全程加密。
 * 扫描、广播、连接由前端做，每接上一台调用 suzu_sync_link_open，之后只收发包。
 *
 * 事件在核心的内部线程上回调，detail 为一层 JSON：
 *   "pair_code"   {"peer","name","platform","code","incoming","role"}  请用户核对短码后调用 suzu_sync_confirm
 *                 （60 秒内）；role 为本机的角色：host 主机 / client 连接方
 *   "paired"      {"peer","name","platform"}                     已加入信任列表（不自动同步，由用户点“立即同步”）
 *   "pair_failed" {"peer","error"}                               取消、超时、被拒或中断，没有传任何数据
 *   "sync_progress" {"peer","stage"}                           prepare / transfer / merge / wait
 *   "synced"      {"peer","ok","error","note","userdb_sent","userdb_received","config_sent","config_received",
 *                  "config_applied"}                             config_applied 为写入的配置项（JSON 数组的字符串），
 *                                                                非 "[]" 时前端按设置页的规则决定是否重新部署
 *   "link"        {"peer","name","platform","up"}               蓝牙接上（up 为 true）或断开了一台设备，不一定已配对。
 *                                                                断开时只有 peer 和 up
 *   "offer"       {"peer","name","text"}                         对方发来 WebDAV 同步设置（ime-303）。含密码，不写日志，
 *                                                                请用户确认后才能保存
 *   "offered"     {"peer","ok","error"}                          suzu_sync_send_offer 的结果。ok 表示送到，对方还没确认 */
typedef struct SuzuSync SuzuSync;
typedef void (*SuzuSyncCallback)(void *user_data, const char *event, const char *detail_json);

/* device_name 为显示给对方的名称，platform 为 "macos" / "windows" / "android"。本机身份保存在用户目录的 suzu_sync/。 */
SUZU_CORE_API SuzuStatus suzu_sync_create(SuzuCore *core, const char *device_name, const char *platform,
                                          SuzuSyncCallback callback, void *user_data, SuzuSync **out);
/* 断开所有连接，等进行中的配对、同步结束。 */
SUZU_CORE_API void suzu_sync_destroy(SuzuSync *sync);
/* {"id","name","platform"}；结果由 suzu_string_free 释放。 */
SUZU_CORE_API SuzuStatus suzu_sync_identity_json(SuzuSync *sync, char **out_json);
/* [{"id","name","platform","userdb","role","config","paired_ms","last_ms","last_ok","last_error"}]：role 为本机的角色
 * （"host" / "client"），config 为主机是否把配置同步给连接方。结果由 suzu_string_free 释放。 */
SUZU_CORE_API SuzuStatus suzu_sync_peers_json(SuzuSync *sync, char **out_json);
/* 向已接上的设备（见 "link" 事件）发起配对，后台进行，结果见事件。as_host 为真时本机做主机（本机的配置同步给对方），
 * 否则对方做主机。没接上时返回 SUZU_E_NOT_FOUND。 */
SUZU_CORE_API SuzuStatus suzu_sync_pair_linked(SuzuSync *sync, const char *peer_id, bool as_host);
/* 用户核对短码后确认或拒绝。没有等待确认的配对时返回 SUZU_E_NOT_FOUND。 */
SUZU_CORE_API SuzuStatus suzu_sync_confirm(SuzuSync *sync, const char *peer_id, bool accept);
/* 立即与已配对设备同步，结果见 "synced" 事件。没接上时返回 SUZU_E_NOT_FOUND。 */
SUZU_CORE_API SuzuStatus suzu_sync_now(SuzuSync *sync, const char *peer_id);
/* 修改同步内容：{"userdb": bool, "config": bool}，只改给出的项；config 只有主机能改，连接方改返回 SUZU_E_VALIDATION。 */
SUZU_CORE_API SuzuStatus suzu_sync_set_peer(SuzuSync *sync, const char *peer_id, const char *prefs_json);
/* 取消配对：从信任列表删掉，之后对方连不进来。 */
SUZU_CORE_API SuzuStatus suzu_sync_forget(SuzuSync *sync, const char *peer_id);

/* 把 WebDAV 同步设置发给已配对的设备，结果见 "offered" 事件。text 是前端之间约定的 JSON，最多 8 KB，核心不解析、不落盘。
 * 没接上时返回 SUZU_E_NOT_FOUND。 */
SUZU_CORE_API SuzuStatus suzu_sync_send_offer(SuzuSync *sync, const char *peer_id, const char *text);
/* 前端能处理 "offer" 事件时打开。默认关着，这时对方会提示本机需要更新。 */
SUZU_CORE_API void suzu_sync_accept_offers(SuzuSync *sync, bool on);

/* 一条蓝牙连接。只在同步页打开时扫描、广播和连接，任一端离开就断开。
 * 服务 7062DE7D-EDB9-4225-A2E3-C54371B9714C，两个特征都不要求加密，不做系统配对：
 *   3EA2051B-9A9B-47B3-A120-DC1ED327CCB1  中心 → 外设，无响应写
 *   FC49797B-D17A-431C-AA87-F11A28C2C029  外设 → 中心，通知
 * Windows 当外设时服务改用 D747AC2E-9D2A-4E0F-99DF-FF430EA79630，特征不变，只有 Windows 会去连。
 * 中心订阅通知后两端各开一条。包的格式见 input-core/src/sync/packet_stream.h，前端原样收发，不用解析。 */
typedef struct SuzuSyncLink SuzuSyncLink;
#define SUZU_SYNC_LINK_DUPLICATE 6   /* closed 的原因：两台设备之间已有另一条连接，一分钟内不要再连这个地址 */
/* 送出一个包，不能阻塞：返回 1 已交给系统；0 系统队列已满，腾出后调用 suzu_sync_link_ready；-1 链路断了。 */
typedef int32_t (*SuzuSyncLinkSend)(void *user_data, const uint8_t *data, int32_t size);
/* 连接用完了，恰好回调一次，之后不再用 user_data。中心收到后立即断开；还在同步页时，可以重新连。
 * reason 见 packet_stream.h 的 LinkClose。与 send 一样在核心的内部线程上回调，不能在里面等 suzu_sync_destroy。 */
typedef void (*SuzuSyncLinkClosed)(void *user_data, int32_t reason);
/* central：本机是中心。max_packet：协商后一个包最多多少字节（至少 20，Windows 为 MaxPduSize - 3，且不超过 512）。 */
SUZU_CORE_API SuzuStatus suzu_sync_link_open(SuzuSync *sync, bool central, int32_t max_packet, SuzuSyncLinkSend send,
                                             SuzuSyncLinkClosed closed, void *user_data, SuzuSyncLink **out);
/* 能收发后调用，此后才会回调 send。 */
SUZU_CORE_API void suzu_sync_link_start(SuzuSyncLink *link);
SUZU_CORE_API void suzu_sync_link_packet(SuzuSyncLink *link, const uint8_t *data, int32_t size);
SUZU_CORE_API void suzu_sync_link_ready(SuzuSyncLink *link);
/* 离开同步页（link_down 为 false，会先告诉对方）或链路已断（true）。之后仍要等 closed。 */
SUZU_CORE_API void suzu_sync_link_close(SuzuSyncLink *link, bool link_down);
/* 释放句柄，在 closed 之后调用；suzu_sync_destroy 之后也可以。 */
SUZU_CORE_API void suzu_sync_link_free(SuzuSyncLink *link);

/* ------------------------------------------------------------------ 离线同步（ime-303，ABI v1 追加） */

/* 设备不同时在线时，经用户自己的 WebDAV 等存储交换加密的同步包。核心不联网，只读写用户目录 suzu_sync/offline/ 下的
 * 同步目录；下载、上传和删除由前端的搬运模块做，两者的约定见 input-core/src/sync/folder_protocol.h。
 *
 * 一次任务：suzu_sync_offline_begin 给出要读的文件；读完调用 suzu_sync_offline_advance，照事件里的结果重新下载、上传或删除，
 * 再调用 advance，直到没有事情可做。没做完就停下时调用 suzu_sync_offline_end 说明原因。中途断了，下次重新 begin 即可。
 *
 * 事件（与蓝牙同步共用 SuzuSyncCallback）：
 *   "offline_step"      {"run","error","busy","moved","refetch","upload","erase","blocked"}  advance 做完了一步，
 *                       后四项是文件名或槽位，每行一个
 *   "offline_progress"  {"done","total"}                       正在合并第几个包。这时那一步还没做完，不能在回调里调用本组接口
 *
 * 除另有说明，正在同步（包括蓝牙同步）时返回 SUZU_E_NOT_READY，不排队；没有开启时返回 SUZU_E_NOT_FOUND；
 * 读写不了本机的记录时返回 SUZU_E_IO。 */

/* 第一台设备：生成同步码。已经开启时返回 SUZU_E_INVALID_ARGUMENT。 */
SUZU_CORE_API SuzuStatus suzu_sync_offline_create(SuzuSync *sync);
/* 用别的设备的同步码加入，不分大小写，忽略空格和连字符。抄错或已经更换过的返回 SUZU_E_VALIDATION，
 * 已经用它加入时返回 SUZU_E_INVALID_ARGUMENT。 */
SUZU_CORE_API SuzuStatus suzu_sync_offline_join(SuzuSync *sync, const char *code);
/* 退出，删掉本机的同步码和记录。词库不受影响，远端的文件留着。 */
SUZU_CORE_API SuzuStatus suzu_sync_offline_leave(SuzuSync *sync);
/* 同步码，分 5 组。只在用户主动查看或复制时调用，不写进日志。结果由 suzu_string_free 释放，下同。 */
SUZU_CORE_API SuzuStatus suzu_sync_offline_code(SuzuSync *sync, char **out_code);
/* 没有开启时为 {"joined":false,"broken"}，broken 为记录读不出来。否则为
 * {"joined":true,"state","busy","pending","rotating","old_spaces","moved_by","error","last_check_ms","last_upload_ms",
 *  "userdb","cold","recent","mapping","devices"}：
 *   state    ok 同步正常 / partial 有别的设备的包读不了 / waiting 本机的改动还没传上去 / moved 同步码已在 moved_by 上更换
 *   rotating 正在更换同步码；old_spaces 是换码后还没清理的旧空间数
 *   devices  [{"slot","self","id","name","platform","time_ms","trouble","unmerged","old"}]，time_ms 为最近上传，
 *            trouble 为 damaged / newer / rollback / content 或空，unmerged 是还没并入本机的类别 */
SUZU_CORE_API SuzuStatus suzu_sync_offline_status_json(SuzuSync *sync, char **out_json);
/* 开关各类内容：{"userdb":bool,"cold":bool,"recent":bool,"mapping":bool}，只改给出的项。之后应马上同步一次。 */
SUZU_CORE_API SuzuStatus suzu_sync_offline_set(SuzuSync *sync, const char *parts_json);

/* 开始一次任务，之前没做完的作废。task_json：{"task":"sync" / "rotate" / "clean_old" / "remove_device","slot","force"}。
 * out_plan_json：{"run","dir","moved","own","known","spaces"}。同步码已在别处更换时也返回 SUZU_E_NOT_FOUND，见状态。 */
SUZU_CORE_API SuzuStatus suzu_sync_offline_begin(SuzuSync *sync, const char *task_json, char **out_plan_json);
/* 做一步，立即返回，结果见 "offline_step"。report_json：{"unread","gone","retried"}，文件名每行一个。 */
SUZU_CORE_API SuzuStatus suzu_sync_offline_advance(SuzuSync *sync, uint64_t run, const char *report_json);
/* 没做完就停下，error 是原因的代号，例如 "network"。 */
SUZU_CORE_API SuzuStatus suzu_sync_offline_end(SuzuSync *sync, uint64_t run, const char *error);

/* 加入信息：服务、地址、账号和同步码，不含密码。地址里夹着账号密码时返回 SUZU_E_VALIDATION。 */
SUZU_CORE_API SuzuStatus suzu_sync_offline_invite(SuzuSync *sync, const char *service, const char *address, const char *account,
                                                  char **out_text);
/* 解出 {"service","address","account","code"}。只给了同步码时另外三项为空。认不出、不完整或抄错时返回 SUZU_E_VALIDATION。 */
SUZU_CORE_API SuzuStatus suzu_sync_offline_parse_invite(const char *text, char **out_json);

/* ------------------------------------------------------------------ 候选框图片（背景与挂件，ABI v1 追加，不需要核心实例） */

/* 设置程序导入图片时调用：调用方把图片解码成 RGBA（每像素 4 字节，非预乘 alpha，按行紧排）传入，
 * 动图的各帧尺寸相同，上下拼接成 frame_count 帧。每帧最长边 8192、最多 240 帧，总像素不超过 6400 万。
 *   SUZU_SKIN_REMOVE_BACKGROUND  去掉与边框同色、从边缘连通的背景，以及横贯整幅的单色分隔线
 *   SUZU_SKIN_PIXEL_ART          尝试还原像素画网格：结果每格一个像素，显示时按最近邻放大
 * 结果裁掉了所有帧共同的透明边。图片全透明或超出上限时返回 SUZU_E_INVALID_ARGUMENT。
 * 结果用 suzu_skin_image_free 释放。 */
#define SUZU_SKIN_REMOVE_BACKGROUND 0x1u
#define SUZU_SKIN_PIXEL_ART 0x2u

typedef struct SuzuSkinImage {
  uint32_t struct_size;
  int32_t width;        /* 每帧的宽高 */
  int32_t height;
  int32_t frame_count;
  uint8_t *rgba;        /* 各帧上下拼接，非预乘 alpha */
  char *svg;            /* 像素画第一帧的 SVG（每格一个方块），不是像素画时为 NULL */
  bool pixel_art;       /* 认出了像素网格 */
  bool background_removed;
  float cell;           /* 像素画每格在原图里的边长（像素） */
} SuzuSkinImage;

SUZU_CORE_API SuzuStatus suzu_skin_process(const uint8_t *rgba, int32_t width, int32_t height, int32_t frame_count,
                                           uint32_t flags, SuzuSkinImage *out);
SUZU_CORE_API void suzu_skin_image_free(SuzuSkinImage *image);

#ifdef __cplusplus
}  /* extern "C" */
#endif

#endif  /* SUZU_CORE_H_ */
