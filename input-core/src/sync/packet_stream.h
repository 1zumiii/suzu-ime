// 在只能收发小包的链路（蓝牙 GATT 的一进一出两个特征）上搭可靠字节流：分片、窗口流控、关闭。
// 与蓝牙接口无关：前端把收到的包交给 on_packet，要发的包经 Send 送出。
//
// 包（多字节整数为大端），首字节是类型：
//   0x10 HELLO   版本 u8，本机接收窗口 u16（包数）。双方各发一次，收到对方的之前不发 DATA
//   0x01 DATA    序号 u32，数据
//   0x02 CREDIT  已读走的 DATA 总数 u32。每读走 1/4 窗口发一次，不占窗口，优先于 DATA
//   0x11 CLOSE   原因 u8。收到后中心要立即断开（外设没有断开对方的接口）
// 链路层自己保证不丢包、不乱序，所以序号对不上就关闭，不重传。
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "sync/channel.h"

namespace suzu::input::sync {

enum class LinkClose : uint8_t {
    Normal = 0,
    Cancelled = 1,   // 用户离开同步页
    Lost = 2,        // 丢包
    Stalled = 3,     // 太久没有进展
    Version = 4,     // 协议版本不同
    Protocol = 5,    // 收到不合协议的包
    Duplicate = 6,   // 两台设备之间已有另一条连接
    Down = 255,      // 链路断了（只在本机用，不发给对方）
};

class PacketStream final : public Stream {
public:
    // 送出一个包：1 已交给系统，0 系统队列已满（腾出后调 on_ready），-1 链路断了。只在内部的发送线程上调用，不持锁
    using Send = std::function<int(const uint8_t * data, size_t n)>;

    // 原型是 1，产品多了互报身份等约定，不能互通
    static constexpr uint8_t kVersion = 2;
    static constexpr size_t kDataHeader = 5;
    static constexpr size_t kMinPacket = 20;   // 协商 MTU 之前的上限

    PacketStream(size_t max_packet, Send send, uint16_t window = 64);
    ~PacketStream() override;

    void start();
    void on_packet(const uint8_t * data, size_t n);
    void on_ready();

    bool read_exact(void * buf, size_t n) override;
    // 返回 true 表示已全部交给系统，不代表对方已收到。同一时刻只能有一个写者
    bool write_all(const void * buf, size_t n) override;
    void close() override { close(LinkClose::Normal); }
    void close(LinkClose why);
    // 读写时多久没有进展就关闭（毫秒）
    void set_timeout(int ms) override;
    // 一条连接上可以先后做几件事，一次会话结束不关闭，由连接的主人决定
    void finish(int) override {}

    // 空闲时等：有数据可读返回 true；wake() 为真或已关闭返回 false
    bool wait_readable(const std::function<bool()> & wake);
    void poke();
    bool closed(LinkClose * why = nullptr) const;
    // 关闭之后调用：等 CLOSE 交给系统（最多 ms 毫秒），之后不会再调 Send
    void join(int ms);

private:
    using Clock = std::chrono::steady_clock;
    void pump();
    void shut(LinkClose why, bool tell_peer);          // 已持锁
    bool wait_progress(std::unique_lock<std::mutex> & lk);

    const size_t max_packet_;
    const Send send_;
    const uint32_t window_;

    mutable std::mutex mu_;
    std::condition_variable cv_;        // 读写者、空闲等待
    std::condition_variable pump_cv_;   // 发送线程
    std::thread pump_thread_;
    bool pump_done_ = false, abandon_ = false;
    std::deque<std::string> control_;
    uint64_t ready_seq_ = 0;
    bool blocked_ = false;

    const char * out_ = nullptr;
    size_t out_left_ = 0;
    uint32_t peer_window_ = 0;          // 收到 HELLO 前为 0
    uint32_t sent_ = 0, acked_ = 0;

    std::deque<std::string> inbox_;
    size_t in_pos_ = 0;
    uint32_t received_ = 0, consumed_ = 0, credited_ = 0;

    Clock::time_point progress_ = Clock::now();
    std::chrono::milliseconds timeout_{15000};
    bool closed_ = false, closed_here_ = false;
    LinkClose why_ = LinkClose::Normal;
};

}  // namespace suzu::input::sync
