// 把新引擎接到 rime_backend 的位置上：RimeCoreState::hollow 不为空时，会话操作全部由这里处理，
// librime 只负责部署和合并方案配置，不建会话、不加载词典。
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "rime/snapshot_builder.h"
#include "suzu_core.h"

struct SuzuSession;

namespace suzu::input {
struct RimeCoreState;
struct RimeSessionState;
}  // namespace suzu::input

namespace suzu::input::hollow {

struct Backend;

// 这个用户目录用不用新引擎。构建时给默认值；环境变量 SUZU_ENGINE 或文件 suzu/engine（内容 rime 或 hollow）可以改，供内部回退与测试
bool wanted(const std::string & user_dir);
std::shared_ptr<Backend> create();

// 会话是否由新引擎处理。没有启用，或第一次准备就失败了（词典读不了等）时返回 false，由旧引擎接手；之后部署成功会再换回来
bool active(const RimeCoreState * st);
bool preparing(const RimeCoreState * st);               // 启动后第一次准备还没完成
// 刚启动、不在部署时，等第一次准备完成，免得最先几个键漏给应用。不要持有 rime_mu
void wait_ready(RimeCoreState * st);

// 部署完成后在后台按新配置重新准备，准备好且没有会话在组字时换上。任意线程，不要持有 rime_mu
void rebuild(RimeCoreState * st);
void shutdown(RimeCoreState * st);                      // 等后台线程结束，放下全部会话。不要持有 rime_mu

// 以下都要持有 rime_mu。引擎还没准备好时按键不处理，快照为空
struct Host { const SuzuSession * owner; const std::string & app_id; bool secure; };
SnapshotData activate(RimeCoreState * st, RimeSessionState * ss, const Host & h);
SnapshotData deactivate(RimeCoreState * st, RimeSessionState * ss, const SuzuSession * owner);
SnapshotData process_key(RimeCoreState * st, RimeSessionState * ss, const Host & h, int32_t code, int32_t mods);
// page_token 为空：作用于当前页
SuzuStatus command(RimeCoreState * st, RimeSessionState * ss, const Host & h, int32_t cmd, const uint64_t * page_token, int32_t arg,
                   SnapshotData & out);
SuzuStatus commit_result(RimeSessionState * ss, uint64_t commit_id, bool ok);
SnapshotData snapshot(RimeCoreState * st, RimeSessionState * ss);
SuzuStatus set_option(RimeCoreState * st, RimeSessionState * ss, const std::string & name, bool value, SnapshotData & out);
SuzuStatus get_option(RimeCoreState * st, RimeSessionState * ss, const std::string & name, bool * out);
SuzuStatus select_schema(RimeCoreState * st, RimeSessionState * ss, const std::string & id, SnapshotData & out);
void destroy_session(RimeCoreState * st, RimeSessionState * ss);

// 设备同步与小黑屋
bool sync(RimeCoreState * st);
struct DeletedWord { std::string dict, code, raw_code, text; };
struct DeletedDict { std::string name; std::vector<DeletedWord> words; };
std::vector<DeletedDict> deleted_words(RimeCoreState * st);
SuzuStatus restore_word(RimeCoreState * st, const std::string & dict, const std::string & raw_code, const std::string & text, std::string * code);

std::string status_fields(RimeCoreState * st);          // 诊断 JSON 的字段；会自己取 rime_mu

}  // namespace suzu::input::hollow
