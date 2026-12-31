#include "model/memo_track.h"

#include <algorithm>

namespace suzu {

namespace {
constexpr size_t kMinOverlap = 4;    // 上文窗口滑动时，首尾至少重叠这么多字才算同一段
constexpr size_t kCurMax = 400;      // 当前这一段最多记这么多字，只用来比对
constexpr int kMaxRewind = 40;       // 退格最多找这么远
constexpr size_t kQueueMax = 600;    // 排队的编号上限；一直没空读时宁可从头来

std::string utf8_of(char32_t c) {
    std::string s;
    if (c < 0x80) {
        s += (char)c;
    } else if (c < 0x800) {
        s += (char)(0xC0 | (c >> 6));
        s += (char)(0x80 | (c & 63));
    } else if (c < 0x10000) {
        s += (char)(0xE0 | (c >> 12));
        s += (char)(0x80 | ((c >> 6) & 63));
        s += (char)(0x80 | (c & 63));
    } else {
        s += (char)(0xF0 | (c >> 18));
        s += (char)(0x80 | ((c >> 12) & 63));
        s += (char)(0x80 | ((c >> 6) & 63));
        s += (char)(0x80 | (c & 63));
    }
    return s;
}

// a 去掉末尾 drop 个字后，它的结尾与 b 的开头最多重叠多少字。whole：a 是完整的一段，整段对上时不要求最少字数
size_t overlap(const std::u32string & a, size_t drop, const std::u32string & b, bool whole) {
    const size_t n = a.size() - drop;
    for (size_t k = std::min(n, b.size()); k > 0; k--) {
        if (k < kMinOverlap && !(whole && k == n)) return 0;
        if (a.compare(n - k, k, b, 0, k) == 0) return k;
    }
    return 0;
}
}  // namespace

std::u32string utf8_to_u32(const std::string & s) {
    std::u32string out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        const int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (n == 0 || i + (size_t)n > s.size()) return {};
        char32_t v = n == 1 ? c : c & (0xFF >> (n + 1));
        for (int k = 1; k < n; k++) {
            const unsigned char d = (unsigned char)s[i + (size_t)k];
            if ((d & 0xC0) != 0x80) return {};
            v = (v << 6) | (d & 63);
        }
        out += v;
        i += (size_t)n;
    }
    return out;
}

void MemoTrack::forget() {
    r_.clear();
    queue_.clear();
    mark_ = kNone;
    cur_.clear();
    cut_ = false;
    at_ = 0;
    before_.reset();
}

bool MemoTrack::read(size_t max) {
    while (max > 0 && !queue_.empty()) {
        if (mark_ == 0) {
            before_ = r_.save();
            mark_ = kNone;
        }
        const size_t n = std::min({max, queue_.size(), mark_});
        const std::vector<int> ids(queue_.begin(), queue_.begin() + (std::ptrdiff_t)n);
        if (!r_.score(ids, {}, nullptr)) {
            forget();   // 停在半途，记忆不可信
            return false;
        }
        queue_.erase(queue_.begin(), queue_.begin() + (std::ptrdiff_t)n);
        if (mark_ != kNone) mark_ -= n;
        max -= n;
    }
    return true;
}

bool MemoTrack::take_rest(std::vector<int> * rest) {
    if (mark_ != kNone) {
        if (mark_ > 0 && !read(mark_)) return false;
        before_ = r_.save();
        mark_ = kNone;
    }
    *rest = std::move(queue_);
    queue_.clear();
    return true;
}

void MemoTrack::sync(const std::u32string & text, int64_t now) {
    if (at_ && (now - at_ > kKeepSec || now < at_ - kKeepSec)) {
        n_.expire++;
        forget();
    }
    if (queue_.size() > kQueueMax) forget();
    at_ = now;
    if (r_.size() == 0 && queue_.empty()) return take(text, true);

    // 退回最少、新读最少的对法
    const bool waiting = mark_ != kNone;   // 当前这一段还没开始读：只在队里退
    const int unread = (int)(waiting ? queue_.size() - mark_ : queue_.size());
    const int reach = std::min({unread + (waiting ? 0 : r_.undoable()), (int)cur_.size(), kMaxRewind});
    int back = -1;
    size_t used = 0, cost = (size_t)-1;
    for (int d = 0; d <= reach && (size_t)d < cost; d++) {
        const size_t k = overlap(cur_, (size_t)d, text, !cut_);
        if (k == 0) continue;
        const size_t c = (size_t)d + text.size() - k;
        if (c < cost) { cost = c; back = d; used = k; }
    }
    if (back > unread && !r_.rewind(back - unread)) back = -1;
    if (back > 0) queue_.resize(queue_.size() - (size_t)std::min(back, unread));
    if (back >= 0) {
        cur_.resize(cur_.size() - (size_t)back);
        if (back) n_.rewind++;
        else if (used == text.size()) n_.keep++;
        else n_.extend++;
        return take(text.substr(used), false);
    }

    // 同一段文字改过，但退得太远：回到这一段开始之前重读
    const bool rewritten = (!cut_ && cur_.size() >= 3 && text.compare(0, 3, cur_, 0, 3) == 0) ||
                           cur_.find(text) != std::u32string::npos;
    if (rewritten) {
        n_.rewrite++;
        if (waiting) {
            queue_.resize(mark_);
        } else {
            queue_.clear();
            if (!before_ || !r_.load(*before_)) r_.clear();
        }
    } else {
        n_.fresh++;
        mark_ = queue_.size();
    }
    cur_.clear();
    return take(text, true);
}

void MemoTrack::take(const std::u32string & s, bool start) {
    const size_t had = queue_.size();
    if (start) {
        queue_.push_back(Refiner::kStart);
        cut_ = false;
    }
    for (char32_t c : s) queue_.push_back(r_.id(utf8_of(c)));
    cur_ += s;
    if (cur_.size() > kCurMax) {
        cur_.erase(0, cur_.size() - kCurMax);
        cut_ = true;
    }
    n_.read += queue_.size() - had;
}

}  // namespace suzu
