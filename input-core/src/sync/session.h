// 设备同步一次会话的内容交换（ime-201），在握手得到的加密通道上进行。
//
//   双方交换 'H'：{"userdb":是否同步词频,"host":本机是否主机,"config":主机是否同步配置,"have":"上次收到对方词典快照的哈希"}
//   词频两端都开才同步（双向）；配置只从主机单向整份覆盖连接方，开关在主机上。
//   I 先发自己的内容再收 R 的，R 收完再发，各以 'E' 结束：'U' 词典快照、'u' 快照没变（哈希同 have）、'C' 配置、'M' 候选映射（双方声明支持并开启时）。
//   双方都先导出、再导入收到的内容，最后交换 'D'（"1" 成功 / "0" 失败）。
#pragma once

#include <functional>
#include <string>

#include "sync/channel.h"
#include "sync/store.h"

namespace suzu::input::sync {

// 同步内容的读写由各端提供：桌面经 Rime 的 sync_user_data 与设置文件，Android 经 JNI
class Host {
public:
    virtual ~Host() = default;
    // 本机词典的最新快照（先让 Rime 写出一份）
    // 本机还没有用户词典时返回 true、snapshot 为空：这次只收不发
    virtual bool export_userdb(std::string * snapshot, std::string * err) = 0;
    // 合并对方的快照（放进同步目录后让 Rime 合并）
    virtual bool import_userdb(const std::string & peer_id, const std::string & snapshot, std::string * err) = 0;
    virtual std::string export_config() = 0;
    // 用对方的配置整份覆盖本机。*applied 为写入的项（JSON 数组），由前端决定是否重新部署
    virtual bool import_config(const std::string & config, std::string * applied, std::string * err) = 0;
    // 小黑屋（suzu/cold_word_drop.tsv + 墓碑状态表）与最近用词（recent_words.tsv），默认空实现
    virtual bool export_cold(std::string * out, std::string * err) {
        (void)err;
        out->clear();
        return true;
    }
    virtual bool import_cold(const std::string & data, std::string * err) {
        (void)data;
        (void)err;
        return true;
    }
    virtual bool export_mapping(std::string * out, std::string * err) = 0;
    virtual bool import_mapping(const std::string & data, std::string * err) = 0;
    virtual bool export_recent(std::string * out, std::string * err) {
        (void)err;
        out->clear();
        return true;
    }
    virtual bool import_recent(const std::string & data, std::string * err) {
        (void)data;
        (void)err;
        return true;
    }
};

struct SessionPrefs {
    bool userdb = true;
    bool cold = true;
    bool recent = true;
    bool mapping = true;
    bool host = false;     // 本机是主机
    bool config = true;    // 本机是主机时：是否把配置同步给对方
    int port = 0;          // 本机监听的端口，告诉对方下次直接连
    std::string have;   // 上次收到对方快照的哈希
    std::string hostname;
    std::function<void(const char *)> progress;
};

struct SessionResult {
    bool ok = false;
    bool unpaired = false;   // 对方已解除配对（回 'X' 帧），本端应同步清除配对状态
    bool busy = false;       // 对方正在和别的设备同步（回 'Z' 帧），这次什么都没传
    std::string error;
    bool userdb_sent = false, userdb_received = false;
    bool cold_sent = false, cold_received = false;
    bool recent_sent = false, recent_received = false;
    bool mapping_sent = false, mapping_received = false;
    bool config_sent = false, config_received = false;
    std::string config_applied = "[]";
    std::string have;   // 这次收到的对方快照的哈希（没收到时沿用原值）
    std::string note;   // 不影响成功的提示（如两端角色对不上）
    int peer_port = 0;  // 对方监听的端口
    std::string peer_hostname;
};

SessionResult run_session(SecureChannel & ch, bool initiator, Host & host, const std::string & peer_id, const SessionPrefs & prefs);

// 快照的哈希（十六进制）
std::string snapshot_hash(const std::string & snapshot);

}  // namespace suzu::input::sync
