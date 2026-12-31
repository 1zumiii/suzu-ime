// 客户端到守护进程的连接：连接、认证、带时限的请求/应答、失败后的指数退避重连、重连后重新下发配置。
// 线程安全（内部一把锁）；所有操作都有总时限，连不上时立即返回失败，绝不拖住输入法线程。
#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace suzu::client {

struct RpcPeer {
    uint32_t generation = 0;
    bool sent = false;
};

class Connection {
public:
    void set_token_dir(const std::string & dir);   // 令牌文件 <dir>/llm_token 所在目录
    std::string token_dir() const;
    void set_port(int port);
    int port() const;

    // 记下一项配置并尝试立即下发；之后每次重连都会重新下发（守护进程重启后默认值会丢）
    void remember_config(const std::string & key, long long value, int timeout_ms);
    // 同上，值为字符串（候选生成的词典目录名）；重连后重新下发
    void remember_lexicon(const std::string & name, int timeout_ms);

    // 一次请求/应答，总时限 timeout_ms（含必要的重连）。连接在上次请求之后才断开（守护进程刚重启）时，立即重连重试一次。
    // extra 非空时，连上的守护进程版本不低于 extra_version 才把它追加为请求的最后一段（按重连后的版本判断）。
    // memo 非空时，连上的守护进程有带记忆的精排才把它放在请求前面（见协议的 V）
    bool rpc(const std::vector<std::string> & req, int timeout_ms, std::vector<std::string> * rep,
             RpcPeer * peer = nullptr, const uint32_t * required_generation = nullptr, int min_version = 0,
             const std::string * extra = nullptr, int extra_version = 0,
             const std::vector<std::string> * memo = nullptr);
    uint32_t generation_for(const std::string & token) const;

    bool connected() const;
    // 当前连接上守护进程的协议版本（握手应答里的版本号）；没有连接时为 0
    int peer_version() const;
    // 最近一次连上的守护进程有没有带记忆的精排；断开后保留上次的值
    bool peer_memo() const;
    uint32_t connected_generation() const;
    void close();

private:
    bool connect_locked(long long deadline);
    void fail_locked();
    void close_locked();
    std::string read_token_locked() const;

    mutable std::mutex mu_;
    int fd_ = -1;
    long long retry_at_ = 0;
    int fail_streak_ = 0;
    int peer_version_ = 0;
    bool peer_memo_ = false;
    uint32_t generation_ = 0;
    std::string peer_token_;   // 同一工作进程断线重连时保留统计
    std::string dir_;
    int port_ = 17920;
    std::map<std::string, long long> config_;
    std::string lexicon_;
};

}  // namespace suzu::client
