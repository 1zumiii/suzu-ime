// 设备同步的连接与握手（ime-201）。
//
// 握手（I 发起，R 应答），握手阶段明文，每条消息前带 4 字节长度：
//   M1 I→R  "SZC1" 模式 承诺       承诺 = BLAKE2b-32(M3)，I 先定死自己的密钥再看 R 的，中间人没法凑短码
//   M2 R→I  R 的 hello             "SZH1" 模式 长期公钥 临时公钥 名称 平台
//   M3 I→R  I 的 hello             R 核对承诺
// 三个 X25519（临时×临时、I 临时×R 长期、I 长期×R 临时）以握手记录的哈希为密钥派生出两个方向的密钥和 6 位短码。
// 拿不到长期私钥就算不出密钥，所以已配对设备之间只要核对对方长期公钥在信任列表里即可。
// 首次配对时双方都还不认识对方的公钥，由用户在两端核对短码相同来排除中间人。
// 派生后双方各发一帧加密的确认，解不开就断开。
//
// 之后每帧：4 字节长度（大端）| 16 字节 MAC | 密文。XChaCha20-Poly1305，nonce 为各方向的帧计数，长度作附加数据。
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "sync/crypto.h"

namespace suzu::input::sync {

// 一帧的上限：词典快照上限 64 MB，加上余量
inline constexpr uint32_t kMaxFrame = (64u << 20) + 4096;
// 握手后、确认对方是已配对设备之前的帧上限（握手、配对、意愿交换的消息都很短）
inline constexpr uint32_t kSmallFrame = 64u << 10;

class Stream {
public:
    virtual ~Stream() = default;
    virtual bool read_exact(void * buf, size_t n) = 0;
    virtual bool write_all(const void * buf, size_t n) = 0;
    virtual void close() = 0;
    // 单次读写的上限（毫秒）
    virtual void set_timeout(int ms) { (void)ms; }
    // 说完了，体面地断开（最多等 ms 毫秒）
    virtual void finish(int ms) {
        (void)ms;
        close();
    }
    // 对方的 IP，不是局域网连接时为空
    virtual std::string peer_host() const { return {}; }
};

// TCP。超时为单次读写的上限（毫秒）
class TcpStream final : public Stream {
public:
    explicit TcpStream(intptr_t sock);
    ~TcpStream() override;
    bool read_exact(void * buf, size_t n) override;
    bool write_all(const void * buf, size_t n) override;
    void close() override;
    void set_timeout(int ms) override;
    // 体面地断开：先关掉发送方向，再把对方已发来的数据读完（最多等 ms 毫秒）才关闭。
    // 直接关闭一个还有没读完数据的连接，Windows 会发 RST，对方还没读到的最后几帧（如 'X'）就被丢掉
    void finish(int ms) override;
    // 对方的 IP（数字形式；IPv4 映射的 IPv6 地址还原成 IPv4），取不到时为空
    std::string peer_host() const override;

private:
    intptr_t sock_;
};

// 按主机名连接时依次试解析出的地址，顺序同 resolve_addresses，用第一个连得上的。
std::unique_ptr<TcpStream> tcp_connect(const std::string & host, int port, int timeout_ms, std::string * err);

// 把主机名解析成数字地址（去重，IPv6 链路本地带网卡），按 address_rank 稳定排序。
// .local 主机名会解析出对方所有网卡的地址，其中代理的虚拟网卡（198.18.0.0/15）、链路本地地址、Teredo
// 在本机常常也“连得上”（被本机代理接走后又断开），握手就报“连接中断”，所以挪到最后；其余保持系统给的顺序，
// getaddrinfo 会把同网段的地址排在前面。解析失败时返回空并写 err。
std::vector<std::string> resolve_addresses(const std::string & host, int port, std::string * err);

// 数字地址往后挪的程度，越小越先试：普通地址 0（保持系统顺序）< 链路本地 1 < 代理虚拟网段 198.18/15 与 Teredo 2。
// 不是数字地址时返回 0。
int address_rank(const std::string & numeric_ip);

class TcpListener {
public:
    TcpListener() = default;
    ~TcpListener();
    TcpListener(const TcpListener &) = delete;
    TcpListener & operator=(const TcpListener &) = delete;
    // port 为 0 时由系统选。监听所有地址（IPv6 双栈，不支持时退回 IPv4）
    bool listen(int port, std::string * err);
    int port() const { return port_; }
    // 等待一个连接，超时返回空
    std::unique_ptr<TcpStream> accept(int timeout_ms);
    void close();

private:
    intptr_t sock_ = -1;
    int port_ = 0;
};

enum class Mode : uint8_t { Pair = 1, Sync = 2, Unpair = 3 };

struct HelloInfo {
    std::string name;
    std::string platform;
};

class SecureChannel {
public:
    SecureChannel(Stream & s, const Key32 & send_key, const Key32 & recv_key);
    ~SecureChannel();
    // 一帧：1 字节类型 + 内容
    bool send(char type, const std::string & payload);
    bool recv(char * type, std::string * payload);
    // 收帧的长度上限（默认 kMaxFrame）。还没确认是已配对设备时压小，免得一帧就要分配 64 MB
    void set_recv_limit(uint32_t n) { limit_ = n; }

private:
    Stream & s_;
    Key32 send_key_, recv_key_;
    uint32_t limit_ = kMaxFrame;
    uint64_t send_n_ = 0, recv_n_ = 0;
};

struct Handshake {
    bool ok = false;
    std::string error;
    Mode mode = Mode::Sync;
    Key32 peer_pub{};
    std::string peer_id;
    HelloInfo peer;
    std::string code;   // 6 位短码，两端相同
    std::unique_ptr<SecureChannel> channel;
};

Handshake handshake_initiator(Stream & s, const KeyPair & id, const HelloInfo & me, Mode mode);
Handshake handshake_responder(Stream & s, const KeyPair & id, const HelloInfo & me);

// 明文帧（握手用）
bool write_frame(Stream & s, const std::string & data);
bool read_frame(Stream & s, std::string * data, uint32_t limit = kMaxFrame);

}  // namespace suzu::input::sync
