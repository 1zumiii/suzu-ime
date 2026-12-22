// 设备同步的词频部分（ime-201）：收发 Rime 用户词典快照。
//
// 合并交给 Rime 自带的 sync_user_data：它把 <同步目录>/<各设备 id>/<词典>.userdb.txt 逐个合并进本机词典，
// 再把本机快照写到 <同步目录>/<本机 id>/。合并时次数取绝对值大的、权重取大的、tick 取最大的，
// 同一份快照合并多次不会重复计数，三台设备互相转发也不会。
//
// 这里只负责：读出本机快照、把对方的快照规范化（去 CR，#@/db_name 换成本机词典名）后放进对方的目录。
// 放好后由调用方触发 sync_user_data（suzu_core_sync_user_data）。
#pragma once

#include <cstdint>
#include <string>

#include "suzu_core.h"

namespace suzu::input::sync {

// 快照大小上限：4 万条约 2 MB，留足余量
inline constexpr int64_t kMaxSnapshotBytes = 64ll << 20;

// installation.yaml 顶层的一项（一层 key: value，值可能带引号）；没有时为空
std::string installation_value(const std::string & user_dir, const std::string & key);
// installation.yaml 里的 installation_id；没有时为空（Rime 部署过一次后才有）
std::string installation_id(const std::string & user_dir);
// installation.yaml 里的 sync_dir；没有时为 <用户目录>/sync（与 Rime 的默认值相同）
std::string sync_dir(const std::string & user_dir);

// 收到的快照规范化：换行统一成 LF，#@/db_name 换成 db_name。不是 Rime 用户词典快照时返回 false，*err 为原因
bool normalize_snapshot(const std::string & in, const std::string & db_name, std::string * out, std::string * err);

// 对方的快照放到 <同步目录>/<peer_id>/<db_name>.userdb.txt（原子替换）。
// peer_id 只能由字母、数字、- 和 _ 组成，且不能是本机 id
SuzuStatus stage_peer_snapshot(const std::string & user_dir, const std::string & peer_id, const std::string & db_name,
                               const std::string & snapshot, std::string * err);

// 收下的那份对方快照，没有时为空
std::string read_peer_snapshot(const std::string & user_dir, const std::string & peer_id, const std::string & db_name);

// 发给各设备的快照留在这里（<设备 id>.txt），下次只发变化
std::string sent_snapshot_dir(const std::string & user_dir);

// 解除配对后删掉对方留在 <同步目录>/<peer_id>/ 的快照，以及发给对方的那份
void remove_peer_snapshot(const std::string & user_dir, const std::string & peer_id);

// 读本机快照 <同步目录>/<本机 id>/<db_name>.userdb.txt。先调 sync_user_data 让 Rime 写出最新的一份
SuzuStatus read_own_snapshot(const std::string & user_dir, const std::string & db_name, std::string * out);

}  // namespace suzu::input::sync
