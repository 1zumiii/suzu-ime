// 设备同步一次会话的内容交换（ime-201），在握手得到的加密通道上进行。
//
//   双方交换 'H'：{"userdb":是否同步词频,"host":本机是否主机,"config":主机是否同步配置,"have":"上次收到对方词典快照的哈希"}
//   词频两端都开才同步（双向）；配置只从主机单向整份覆盖连接方，开关在主机上。
//   I 先发自己的内容再收 R 的，R 收完再发，各以 'E' 结束：'U' 词典快照、'u' 快照没变（哈希同 have）、'C' 配置、'M' 候选映射（双方声明支持并开启时）。
//   双方都先导出、再导入收到的内容，最后交换 'D'（"1" 成功 / "0" 失败）。
//
//   第 2 版（'H' 里 "v":2，两端都是才用；旧版会忽略不认识的项）：
//   - "base" 是手上那份对方快照的 id。对方也留着同一份时只发变化：'W' 增量（snapshot_patch.h），否则照旧发 'U'
//   - "cold_sum"、"recent_sum"、"mapping_sum" 是各类内容的哈希，两端相同就都不发
//   - 'c' 是压缩过的一帧，解开后第一个字节是原来的类型
//
//   'S' 是用户主动发给对方的 WebDAV 同步设置（ime-303），内容由前端定，含密码，不写日志。
//   只在对方的 'H' 里有 "offers" 时才发，旧版遇到不认识的帧会断开。"offer_only" 表示这次只传它，不同步别的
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
    // 手上那份对方的快照（上次 import_userdb 存下的），没有时 *out 为空。返回 false 表示这一端不支持增量
    virtual bool peer_snapshot(const std::string & peer_id, std::string * out) {
        (void)peer_id;
        out->clear();
        return false;
    }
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
    std::string have;   // 上次收到对方快照的哈希
    std::string sent_dir;  // 发给各设备的快照留在这里，下次据此只发变化。空 = 每次发整份
    int version = 2;       // 只供测试：1 = 按旧版收发
    std::function<void(const char *)> progress;
    std::string offer;           // 要发给对方的 WebDAV 设置，空 = 没有
    bool offer_only = false;     // 只传 offer
    bool accept_offers = false;  // 本机的前端能接收
};

struct SessionResult {
    bool ok = false;
    bool unpaired = false;   // 对方已解除配对（回 'X' 帧），本端应同步清除配对状态
    bool busy = false;       // 对方正在和别的设备同步（回 'Z' 帧），这次什么都没传
    std::string error;
    bool userdb_sent = false, userdb_received = false;
    bool userdb_partial = false;   // 发出的词频只含变化
    bool bad_base = false;         // 增量拼不回来：手上那份不可信，要删掉重收整份
    bool cold_sent = false, cold_received = false;
    bool recent_sent = false, recent_received = false;
    bool mapping_sent = false, mapping_received = false;
    bool config_sent = false, config_received = false;
    std::string config_applied = "[]";
    std::string have;   // 这次收到的对方快照的哈希（没收到时沿用原值）
    bool offer_only = false;   // 任一端说了只传 offer：不算一次同步
    bool offer_sent = false;
    bool offer_unsupported = false;   // 对方的版本不能接收
    std::string offer;   // 收到的
    std::string note;   // 不影响成功的提示（如两端角色对不上）
};

SessionResult run_session(SecureChannel & ch, bool initiator, Host & host, const std::string & peer_id, const SessionPrefs & prefs);

// 一份 offer 最多多少字节
constexpr size_t kMaxOffer = 8192;

// 快照的哈希（十六进制）
std::string snapshot_hash(const std::string & snapshot);

}  // namespace suzu::input::sync
