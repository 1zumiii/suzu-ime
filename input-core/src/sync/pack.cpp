#include "sync/pack.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace suzu::input::sync {

namespace {

constexpr int kModels = 6, kTableBits = 20;

// 概率用 12 位整数。squash 是 logistic 函数的定点近似，stretch 是它的反函数
int squash(int d) {
    static constexpr int t[33] = {1, 2, 3, 6, 10, 16, 27, 45, 73, 120, 194, 310, 488, 747, 1101, 1546, 2047,
                                  2549, 2994, 3348, 3607, 3785, 3901, 3975, 4024, 4050, 4068, 4079, 4085, 4089, 4092, 4093, 4094};
    if (d > 2047) return 4095;
    if (d < -2047) return 0;
    const int w = d & 127, i = (d >> 7) + 16;
    return (t[i] * (128 - w) + t[i + 1] * w + 64) >> 7;
}

const std::array<int16_t, 4096> & stretch_table() {
    static const std::array<int16_t, 4096> t = [] {
        std::array<int16_t, 4096> s{};
        int pi = 0;
        for (int x = -2047; x <= 2047; x++) {
            const int v = squash(x);
            for (int i = pi; i <= v; i++) s[static_cast<size_t>(i)] = static_cast<int16_t>(x);
            pi = v + 1;
        }
        for (int i = pi; i < 4096; i++) s[static_cast<size_t>(i)] = 2047;
        return s;
    }();
    return t;
}

uint32_t checksum(const std::string & s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    return h;
}

// 用几种长度的上文各预测下一位，再按历史表现加权
class Model {
public:
    Model() : table_(static_cast<size_t>(kModels) << kTableBits, 32768), weight_(256 * kModels, 65536 * 3 / 10) { next_byte(); }

    int p() {   // 下一位为 1 的概率，1..4095
        int64_t dot = 0;
        const int32_t * w = &weight_[partial_ * kModels];
        for (size_t i = 0; i < kModels; i++) {
            slot_[i] = &table_[(i << kTableBits) + ((base_[i] + partial_ * 0x9E3779B1u) >> (32 - kTableBits))];
            in_[i] = stretch_table()[*slot_[i] >> 4];
            dot += static_cast<int64_t>(in_[i]) * w[i];
        }
        pr_ = squash(static_cast<int>(std::clamp<int64_t>(dot / 65536, -2047, 2047)));
        return pr_ = std::clamp(pr_, 1, 4095);
    }

    void update(int bit) {
        const int err = ((bit << 12) - pr_) * 7;
        int32_t * w = &weight_[partial_ * kModels];
        for (size_t i = 0; i < kModels; i++) {
            w[i] += (in_[i] * err + 0x2000) / 0x4000;
            uint16_t & t = *slot_[i];
            if (bit) t = static_cast<uint16_t>(t + ((65535 - t) >> 4));
            else t = static_cast<uint16_t>(t - (t >> 4));
        }
        partial_ = partial_ * 2 + static_cast<uint32_t>(bit);
        if (partial_ < 256) return;
        const uint32_t c = partial_ & 255;
        partial_ = 1;
        last_ = last_ << 8 | c;
        if (c == '\n') { field_ = 0; word_ = 0; }
        else if (c == '\t' || c == ' ' || c == '=') { field_++; word_ = 0; }
        else word_ = (word_ + c + 1) * 0x2F0B4C47u;
        next_byte();
    }

private:
    void next_byte() {
        const uint32_t h[kModels] = {0, static_cast<uint32_t>(last_ & 0xff), static_cast<uint32_t>(last_ & 0xffff), static_cast<uint32_t>(last_ & 0xffffff),
                                     static_cast<uint32_t>(last_), word_ ^ field_ * 0x3D4D51CBu};
        for (size_t i = 0; i < kModels; i++) {
            uint32_t x = (h[i] + static_cast<uint32_t>(i)) * 0x9E3779B1u;
            x ^= x >> 15;
            base_[i] = x * 0x85EBCA77u;
        }
    }

    std::vector<uint16_t> table_;
    std::vector<int32_t> weight_;
    uint16_t * slot_[kModels] = {};
    int in_[kModels] = {};
    uint32_t base_[kModels] = {};
    uint32_t partial_ = 1, word_ = 0, field_ = 0;
    uint64_t last_ = 0;
    int pr_ = 2048;
};

}  // namespace

// 格式：4 字节原长、4 字节校验（小端），随后是算术编码的数据
std::string pack(const std::string & plain) {
    std::string out;
    for (uint32_t v : {static_cast<uint32_t>(plain.size()), checksum(plain)})
        for (int i = 0; i < 4; i++) out += static_cast<char>(v >> (8 * i));
    Model m;
    uint32_t lo = 0, hi = 0xffffffffu;
    for (unsigned char c : plain) {
        for (int i = 7; i >= 0; i--) {
            const int bit = c >> i & 1;
            const uint32_t mid = lo + static_cast<uint32_t>((static_cast<uint64_t>(hi - lo) * static_cast<uint32_t>(m.p())) >> 12);
            if (bit) hi = mid; else lo = mid + 1;
            m.update(bit);
            while (((lo ^ hi) & 0xff000000u) == 0) {
                out += static_cast<char>(hi >> 24);
                lo <<= 8;
                hi = hi << 8 | 255;
            }
        }
    }
    for (int i = 3; i >= 0; i--) out += static_cast<char>(lo >> (8 * i));
    return out;
}

bool unpack(const std::string & packed, size_t limit, std::string * plain) {
    plain->clear();
    if (packed.size() < 12) return false;
    size_t at = 0;
    const auto next = [&]() -> uint32_t { return at < packed.size() ? static_cast<unsigned char>(packed[at++]) : (at++, 0u); };
    uint32_t size = 0, sum = 0, x = 0;
    for (int i = 0; i < 4; i++) size |= next() << (8 * i);
    for (int i = 0; i < 4; i++) sum |= next() << (8 * i);
    if (size > limit) return false;
    for (int i = 0; i < 4; i++) x = x << 8 | next();
    Model m;
    uint32_t lo = 0, hi = 0xffffffffu;
    while (plain->size() < size) {
        uint32_t c = 0;
        for (int i = 0; i < 8; i++) {
            const uint32_t mid = lo + static_cast<uint32_t>((static_cast<uint64_t>(hi - lo) * static_cast<uint32_t>(m.p())) >> 12);
            const int bit = x <= mid;
            if (bit) hi = mid; else lo = mid + 1;
            m.update(bit);
            c = c << 1 | static_cast<uint32_t>(bit);
            while (((lo ^ hi) & 0xff000000u) == 0) {
                lo <<= 8;
                hi = hi << 8 | 255;
                x = x << 8 | next();
            }
        }
        *plain += static_cast<char>(c);
        if (at > packed.size() + 8) return false;   // 数据提前结束
    }
    return checksum(*plain) == sum;
}

}  // namespace suzu::input::sync
