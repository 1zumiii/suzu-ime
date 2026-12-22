// 输入引擎的后端：准备与换上引擎，管理各输入框的会话。
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "backend/snapshot_builder.h"
#include "suzu_core.h"

struct SuzuSession;

namespace suzu::input {
struct RimeCoreState;
struct RimeSessionState;
struct UserSyncResult;
}  // namespace suzu::input
namespace suzu::session { class FlatConfig; }

namespace suzu::input::hollow {

struct Backend;
class Engine;
class Session;

// 启用新引擎，开始在后台准备。st->core 要先填好。用户目录里的方案或词典用不了时改用内置的，修好后自动换回来
// announce：第一次准备好也通知前端。平时只通知之后的变化
void start(RimeCoreState * st, bool announce = false);
bool preparing(const RimeCoreState * st);               // 还没有能用的引擎，正在准备
SuzuDeployState deploy_state(const RimeCoreState * st);
// 刚启动时等第一次准备完成，免得最先几个键漏给应用。不要持有 rime_mu
void wait_ready(RimeCoreState * st);

// 在后台重新合并配置、准备词典，好了且没有会话在组字时换上。用过的文件变了会自动调用，平时不必手动触发。任意线程
void rebuild(RimeCoreState * st, bool force_index = false);
void settings_changed(RimeCoreState * st);               // 设置页刚保存过：立即看一眼文件，不等下一次按键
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
// 手机端直接用会话与引擎。引擎还没准备好时为空；指针用到放开 rime_mu 为止
Session * session(RimeCoreState * st, RimeSessionState * ss);
Engine * engine(RimeCoreState * st);

// 设备同步与小黑屋
SuzuStatus start_sync(RimeCoreState * st, std::shared_ptr<UserSyncResult> result);   // 在后台做，结果写进 result
bool syncing(const RimeCoreState * st);
struct DeletedWord { std::string dict, code, raw_code, text; };
struct DeletedDict { std::string name; std::vector<DeletedWord> words; };
std::vector<DeletedDict> deleted_words(RimeCoreState * st);
SuzuStatus restore_word(RimeCoreState * st, const std::string & dict, const std::string & raw_code, const std::string & text, std::string * code, bool * already);

// suzu_core_config_get_json 与 suzu_core_schema_list_json
SuzuStatus config_json(RimeCoreState * st, const std::string & config_id, const std::string & key, std::string * out);
SuzuStatus config_get(RimeCoreState * st, const std::string & config_id, const std::string & key, char ** out_json);   // 先看热更新的覆盖值
SuzuStatus schema_list(RimeCoreState * st, std::string * out);
std::shared_ptr<const session::FlatConfig> schema_config(RimeCoreState * st, const std::string & id);   // 正在用的方案；不是它时为空

std::string status_fields(RimeCoreState * st);          // 诊断 JSON 的字段；会自己取 rime_mu

}  // namespace suzu::input::hollow
