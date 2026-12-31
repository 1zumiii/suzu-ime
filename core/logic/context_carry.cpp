#include "logic/context_carry.h"

#include <algorithm>
#include <vector>

#include "logic/utf8.h"

namespace suzu::logic {

namespace {
constexpr size_t kCurMax = 200;     // 眼前这一段最多记这么多字
constexpr size_t kMinOverlap = 4;   // 上文窗口滑动时，首尾至少重叠这么多字才算同一段
constexpr char32_t kStop = U'。';

std::u32string decode(const std::string & s) {
    std::vector<uint32_t> cps;
    if (!utf8_decode(s, cps)) return {};
    return std::u32string(cps.begin(), cps.end());
}

void keep_last(std::u32string & s, size_t n) {
    if (s.size() > n) s.erase(0, s.size() - n);
}

// a 的末尾与 b 的开头最多重叠多少字
size_t overlap(const std::u32string & a, const std::u32string & b) {
    for (size_t k = std::min(a.size(), b.size()); k >= kMinOverlap; k--)
        if (a.compare(a.size() - k, k, b, 0, k) == 0) return k;
    return 0;
}

// 同一段文字退回去改过：开头三个字没变，或者只剩原来的一部分
bool rewound(const std::u32string & prev, const std::u32string & now) {
    return (prev.size() >= 3 && now.compare(0, 3, prev, 0, 3) == 0) || prev.find(now) != std::u32string::npos;
}

bool starts_with(const std::u32string & s, const std::u32string & head) { return s.compare(0, head.size(), head) == 0; }
}  // namespace

void ContextCarry::clear() {
    past_.clear();
    cur_.clear();
    at_ = 0;
}

void ContextCarry::note(const std::string & seen, int64_t now) {
    if (at_ && now - at_ > kKeepSec) clear();
    const std::u32string s = decode(seen);
    if (s.empty()) return;
    at_ = now;
    if (cur_.empty() || starts_with(s, cur_)) {
        cur_ = s;
    } else if (const size_t k = overlap(cur_, s)) {
        cur_ += s.substr(k);
    } else if (rewound(cur_, s)) {
        cur_ = s;
    } else {
        if (!past_.empty() && past_.back() != kStop) past_ += kStop;
        past_ += cur_;
        keep_last(past_, kTail);
        cur_ = s;
    }
    keep_last(cur_, kCurMax);
}

std::string ContextCarry::join(const std::string & seen, int64_t now) const {
    if (seen.empty() || !at_ || now - at_ > kKeepSec) return seen;
    const std::u32string s = decode(seen);
    if (s.empty() || s.size() >= static_cast<size_t>(kShort)) return seen;
    std::u32string head = past_;
    const bool same = cur_.empty() || starts_with(s, cur_) || overlap(cur_, s) || rewound(cur_, s);
    if (!same) {
        if (!head.empty() && head.back() != kStop) head += kStop;
        head += cur_;
    }
    if (head.empty()) return seen;
    keep_last(head, kTail);
    if (head.back() != kStop) head += kStop;
    std::string out;
    for (char32_t c : head) out += utf8_char(static_cast<uint32_t>(c));
    return out + seen;
}

}  // namespace suzu::logic
