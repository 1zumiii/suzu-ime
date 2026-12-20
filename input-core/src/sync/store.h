// 设备同步的本机身份与已配对设备（ime-201）。都在 <用户目录>/suzu_sync/ 下：
//   identity.key   本机长期私钥（十六进制），首次使用时生成；POSIX 上权限 0600
//   peers.tsv      已配对设备，一行一台
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "sync/crypto.h"

namespace suzu::input::sync {

struct Peer {
    std::string id;          // device_id_of(pub)
    std::string name;
    std::string platform;    // macos / windows / android
    Key32 pub{};
    bool paired = true;      // false 表示已解除配对，仅保留历史同步状态与偏好，重新配对时恢复
    bool userdb = true;      // 词频双向同步
    bool cold = true;        // 小黑屋（删词、隐藏、降频、置顶）双向同步（含墓碑）
    bool recent = true;      // 最近用词双向同步
    bool mapping = true;      // 候选映射双向同步
    // 配对时由发起方定下的角色：主机的配置单向整份覆盖连接方。host 为本机是主机；
    // config 只在本机是主机时有意义：是否把配置同步给对方（默认开，配对时双方已在核码弹窗里看到）
    bool host = false;
    bool config = true;
    int64_t paired_ms = 0;
    int64_t last_ms = 0;     // 最近一次同步结束的时间
    bool last_ok = false;
    std::string last_error;
    std::string have;        // 上次收到对方词典快照的哈希，对方的快照没变就不再发
    std::string addr;        // 最近一次连通时对方的地址（host:port），没开附近设备发现时“立即同步”用它
    std::string hostname;    // 已配对设备通过加密通道提供的 .local 主机名
};

class Store {
public:
    explicit Store(std::string user_dir);

    // 读出或生成本机私钥。失败（目录不可写、没有随机数）返回 false
    bool identity(KeyPair * out);

    // 仅返回当前已配对的设备
    std::vector<Peer> peers() const;
    // 仅查找当前已配对的设备
    std::optional<Peer> find(const std::string & id) const;
    // 查找任意记录（含已解除配对的历史记录），用于重配时恢复偏好与上次同步状态
    std::optional<Peer> find_any(const std::string & id) const;
    // 按 id 新增或替换
    bool put(const Peer & p);
    // 在锁内读、改、写一台仍为已配对的设备，避免 find 与 put 之间并发的解除配对、改开关被旧副本覆盖。
    // expect_pub 非空时还要求信任公钥与之一致。fn 返回 false 表示放弃修改。
    // 记录不存在、已解除配对、公钥不符或 fn 放弃时返回 false 且不写文件；写入失败也返回 false
    bool update(const std::string & id, const std::function<bool(Peer &)> & fn, const Key32 * expect_pub = nullptr);
    // 解除配对：清空信任公钥并标为未配对，保留历史同步状态与偏好（have 清空：对方的快照已删）
    bool remove(const std::string & id);

    std::string dir() const;

private:
    std::string user_dir_;
};

}  // namespace suzu::input::sync
