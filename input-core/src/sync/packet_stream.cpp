#include "sync/packet_stream.h"

#include <algorithm>
#include <cstring>

namespace suzu::input::sync {

namespace {

enum : uint8_t { kData = 0x01, kCredit = 0x02, kHello = 0x10, kClose = 0x11 };

uint32_t u32(const uint8_t * p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

std::string head(uint8_t type, uint32_t v) {
    return {char(type), char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
}

}  // namespace

PacketStream::PacketStream(size_t max_packet, Send send, uint16_t window)
    : max_packet_(std::max(max_packet, kMinPacket)), send_(std::move(send)), window_(std::max<uint16_t>(window, 1)) {
    control_.push_back({char(kHello), char(kVersion), char(window_ >> 8), char(window_)});
}

PacketStream::~PacketStream() {
    close(LinkClose::Normal);
    join(0);
}

void PacketStream::start() {
    std::lock_guard<std::mutex> lk(mu_);
    if (pump_thread_.joinable() || closed_) return;
    pump_thread_ = std::thread([this] { pump(); });
}

void PacketStream::pump() {
    std::unique_lock<std::mutex> lk(mu_);
    while (!abandon_) {
        const bool data = !closed_ && out_left_ > 0 && peer_window_ > 0 && sent_ - acked_ < peer_window_;
        if (blocked_ || (control_.empty() && !data)) {
            if (closed_ && control_.empty()) break;
            pump_cv_.wait(lk);
            continue;
        }
        const bool ctl = !control_.empty();
        std::string p;
        size_t n = 0;
        if (ctl) {
            p = control_.front();
        } else {
            n = std::min(max_packet_ - kDataHeader, out_left_);
            p = head(kData, sent_++);   // 先记上：对方的确认可能比 send 返回还早
            p.append(out_, n);
        }
        const uint64_t seq = ready_seq_;
        lk.unlock();
        const int r = send_(reinterpret_cast<const uint8_t *>(p.data()), p.size());
        lk.lock();
        if (r < 0) {
            control_.clear();
            shut(LinkClose::Down, false);
            break;
        }
        if (r == 0) {
            if (!ctl) sent_--;
            blocked_ = seq == ready_seq_;   // 交给系统的这一会儿里已经腾出来了就立刻重试
            continue;
        }
        if (ctl) {
            // 等的时候可能被 shut 清空并换成 CLOSE，只去掉刚发的那个
            if (!control_.empty() && control_.front() == p) control_.pop_front();
            continue;
        }
        if (out_left_ >= n) {               // 写者可能已因关闭离开
            out_ += n;
            out_left_ -= n;
        }
        progress_ = Clock::now();
        if (out_left_ == 0) cv_.notify_all();
    }
    pump_done_ = true;
    cv_.notify_all();
}

void PacketStream::on_ready() {
    std::lock_guard<std::mutex> lk(mu_);
    ready_seq_++;
    blocked_ = false;
    pump_cv_.notify_all();
}

void PacketStream::on_packet(const uint8_t * p, size_t n) {
    std::lock_guard<std::mutex> lk(mu_);
    if (closed_ || !p || n == 0) return;
    switch (p[0]) {
        case kHello:
            if (n < 4 || peer_window_) return shut(LinkClose::Protocol, true);
            if (p[1] != kVersion) return shut(LinkClose::Version, true);
            peer_window_ = uint32_t(p[2]) << 8 | p[3];
            if (!peer_window_) return shut(LinkClose::Protocol, true);
            break;
        case kData:
            if (n <= kDataHeader) return shut(LinkClose::Protocol, true);
            if (u32(p + 1) != received_) return shut(LinkClose::Lost, true);
            if (received_ - consumed_ >= window_) return shut(LinkClose::Protocol, true);
            received_++;
            inbox_.emplace_back(reinterpret_cast<const char *>(p) + kDataHeader, n - kDataHeader);
            break;
        case kCredit: {
            if (n < 5) return shut(LinkClose::Protocol, true);
            const uint32_t v = u32(p + 1);
            if (v - acked_ > sent_ - acked_) return shut(LinkClose::Protocol, true);
            acked_ = v;
            break;
        }
        case kClose:
            return shut(n >= 2 && p[1] <= uint8_t(LinkClose::Duplicate) ? LinkClose(p[1]) : LinkClose::Protocol, false);
        default:
            return shut(LinkClose::Protocol, true);
    }
    progress_ = Clock::now();
    cv_.notify_all();
    pump_cv_.notify_all();
}

void PacketStream::shut(LinkClose why, bool tell_peer) {
    if (closed_) return;
    closed_ = true;
    why_ = why;
    control_.clear();
    if (tell_peer) control_.push_back({char(kClose), char(why)});
    cv_.notify_all();
    pump_cv_.notify_all();
}

void PacketStream::close(LinkClose why) {
    std::lock_guard<std::mutex> lk(mu_);
    closed_here_ = true;
    shut(why, why != LinkClose::Down);
}

void PacketStream::set_timeout(int ms) {
    std::lock_guard<std::mutex> lk(mu_);
    timeout_ = std::chrono::milliseconds(ms);
    progress_ = Clock::now();
}

bool PacketStream::wait_progress(std::unique_lock<std::mutex> & lk) {
    const auto until = progress_ + timeout_;
    if (Clock::now() < until) cv_.wait_until(lk, until);
    if (!closed_ && Clock::now() >= progress_ + timeout_) shut(LinkClose::Stalled, true);
    return !closed_;
}

bool PacketStream::write_all(const void * buf, size_t n) {
    std::unique_lock<std::mutex> lk(mu_);
    if (closed_) return false;
    out_ = static_cast<const char *>(buf);
    out_left_ = n;
    progress_ = Clock::now();
    pump_cv_.notify_all();
    while (out_left_ > 0 && !closed_) wait_progress(lk);
    const bool ok = out_left_ == 0;
    out_ = nullptr;
    out_left_ = 0;
    return ok;
}

// 对方关闭前已送到的数据仍可读完；本机关闭后立即失败
bool PacketStream::read_exact(void * buf, size_t n) {
    auto * to = static_cast<char *>(buf);
    std::unique_lock<std::mutex> lk(mu_);
    progress_ = Clock::now();
    while (n > 0) {
        if (closed_here_) return false;
        if (inbox_.empty()) {
            if (closed_) return false;
            wait_progress(lk);
            continue;
        }
        const std::string & p = inbox_.front();
        const size_t take = std::min(n, p.size() - in_pos_);
        std::memcpy(to, p.data() + in_pos_, take);
        to += take;
        n -= take;
        in_pos_ += take;
        if (in_pos_ < p.size()) continue;
        inbox_.pop_front();
        in_pos_ = 0;
        consumed_++;
        if (closed_ || consumed_ - credited_ < std::max<uint32_t>(1, window_ / 4)) continue;
        credited_ = consumed_;
        control_.push_back(head(kCredit, consumed_));
        pump_cv_.notify_all();
    }
    return true;
}

bool PacketStream::wait_readable(const std::function<bool()> & wake) {
    std::unique_lock<std::mutex> lk(mu_);
    cv_.wait(lk, [&] { return closed_ || !inbox_.empty() || wake(); });
    return !closed_here_ && !inbox_.empty();
}

void PacketStream::poke() {
    std::lock_guard<std::mutex> lk(mu_);
    cv_.notify_all();
}

bool PacketStream::closed(LinkClose * why) const {
    std::lock_guard<std::mutex> lk(mu_);
    if (closed_ && why) *why = why_;
    return closed_;
}

void PacketStream::join(int ms) {
    std::unique_lock<std::mutex> lk(mu_);
    if (!pump_thread_.joinable()) return;
    cv_.wait_for(lk, std::chrono::milliseconds(ms), [&] { return pump_done_; });
    abandon_ = true;
    pump_cv_.notify_all();
    lk.unlock();
    pump_thread_.join();
}

}  // namespace suzu::input::sync
