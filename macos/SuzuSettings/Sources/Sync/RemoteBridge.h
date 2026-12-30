// 设置程序里 Swift 或 C#（Windows，经 SuzuControl.dll）与共享搬运代码（input-core/src/sync/remote/）之间的一层 C 接口。
// 发请求、与核心通信都由设置程序实现，作为回调传进来。所有函数都会阻塞，在后台线程调用。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef __clang__   /* MSVC 没有可空性标注 */
#define _Nonnull
#define _Nullable
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  const char *_Nonnull method;
  const char *_Nonnull const *_Nullable path; /* 相对同步目录的路径段，未编码 */
  size_t path_count;
  bool directory;
  const char *_Nonnull const *_Nullable headers; /* 名称、值交替 */
  size_t header_count;                          /* 有几对 */
  const void *_Nullable body;
  size_t body_size;
} SuzuRemoteRequest;

/* 回调往里填响应 */
typedef struct SuzuRemoteResponse SuzuRemoteResponse;
/* error 为 remote::Error 的代号，例如 "network"，收到响应时为空串 */
void suzu_remote_response_set(SuzuRemoteResponse *_Nonnull r, int status, const char *_Nonnull error, const void *_Nullable body, size_t size);
void suzu_remote_response_header(SuzuRemoteResponse *_Nonnull r, const char *_Nonnull name, const char *_Nonnull value);

/* 回调往里填一段 JSON */
typedef struct SuzuRemoteReply SuzuRemoteReply;
void suzu_remote_reply(SuzuRemoteReply *_Nonnull r, const char *_Nonnull json);

typedef struct {
  void *_Nullable context;
  void (*_Nonnull http)(void *_Nullable context, const SuzuRemoteRequest *_Nonnull request, SuzuRemoteResponse *_Nonnull response);
  bool (*_Nonnull cancelled)(void *_Nullable context);
} SuzuRemoteHttp;

/* 与 remote::CorePort 相同，参数和结果是 folder_protocol.h 的 JSON */
typedef struct {
  void *_Nullable context;
  bool (*_Nonnull begin)(void *_Nullable context, const char *_Nonnull task, SuzuRemoteReply *_Nonnull plan);
  void (*_Nonnull advance)(void *_Nullable context, uint64_t run, const char *_Nonnull report, SuzuRemoteReply *_Nonnull step);
  void (*_Nonnull end)(void *_Nullable context, uint64_t run, const char *_Nonnull error);
} SuzuRemoteCore;

/* 返回的字符串都用 suzu_remote_free 释放 */
void suzu_remote_free(char *_Nullable s);

/* 可用的服务：[{"id","name","fields":[{"kind":"url|account|password|text","key","label","preset","help_url"}]}]。没有编进适配器时为 [] */
char *_Nonnull suzu_remote_adapters(void);

/* 保存前的检查：{"error","detail","step":"list|write|read","left_over":bool,"spaces":个数}。error 为空表示通过 */
char *_Nonnull suzu_remote_probe(const char *_Nonnull adapter, SuzuRemoteHttp http, const char *_Nonnull name);

/* 做一次任务。task 是 folder_protocol.h 的 Task，server 见 transfer.h。
 * {"ok","busy","moved","failure":远端错误的代号,"retry_after":秒,"error":核心给的原因,"blocked":换行分隔} */
char *_Nonnull suzu_remote_run(const char *_Nonnull adapter, SuzuRemoteHttp http, SuzuRemoteCore core, const char *_Nonnull task,
                               const char *_Nonnull server);

/* 失败后等多少秒可以自动重试，-1 为要等用户处理。failure 是上面的代号，retry_after 照原样传回，failures 为连续失败几次 */
int suzu_remote_retry(const char *_Nonnull failure, int retry_after, int failures);

#ifdef __cplusplus
}
#endif
