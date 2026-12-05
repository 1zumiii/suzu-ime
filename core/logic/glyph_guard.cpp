#include "logic/glyph_guard.h"

#include <algorithm>
#include <cctype>
#include <fstream>

#include "logic/clock.h"
#include "logic/utf8.h"

namespace suzu::logic {

namespace {
constexpr int kCheckSec = 10;

// 读开头的十六进制数字串；没有返回 false
bool hex_prefix(const std::string & s, size_t & i, uint64_t & v) {
    size_t st = i;
    v = 0;
    while (i < s.size() && std::isxdigit(static_cast<unsigned char>(s[i]))) {
        const char c = s[i];
        const int d = std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : (std::tolower(c) - 'a' + 10);
        if (v < (1ull << 40)) v = v * 16 + d;
        i++;
    }
    return i > st;
}
}  // namespace

void GlyphGuard::set_user_dir(const std::string & dir) {
    std::lock_guard<std::mutex> lk(mu_);
    std::string p = dir.empty() ? "" : dir + "/glyph_missing.txt";
    if (p != path_) { path_ = p; has_checked_ = false; size_ = -1; lo_.clear(); hi_.clear(); }
}

void GlyphGuard::refresh(bool force) {
    std::lock_guard<std::mutex> lk(mu_);
    const long long now = now_sec();
    if (!force && has_checked_ && now - checked_ < kCheckSec) return;
    has_checked_ = true;
    checked_ = now;
    std::ifstream in;
    if (!path_.empty()) in.open(path_, std::ios::binary);
    if (!in) { lo_.clear(); hi_.clear(); size_ = -1; return; }
    in.seekg(0, std::ios::end);
    const long long size = static_cast<long long>(in.tellg());
    if (size == size_) return;
    in.seekg(0);
    std::vector<std::pair<uint32_t, uint32_t>> runs;
    std::string line;
    while (std::getline(in, line)) {
        size_t i = 0;
        uint64_t a, b;
        if (!hex_prefix(line, i, a)) continue;
        b = a;
        if (i < line.size() && line[i] == '-') {
            size_t j = i + 1;
            uint64_t b2;
            if (hex_prefix(line, j, b2)) b = b2;
        }
        if (b >= a && b <= 0xFFFFFFFFull) runs.emplace_back(static_cast<uint32_t>(a), static_cast<uint32_t>(b));
    }
    std::stable_sort(runs.begin(), runs.end(), [](auto & x, auto & y) { return x.first < y.first; });
    lo_.clear(); hi_.clear();
    for (auto & r : runs) { lo_.push_back(r.first); hi_.push_back(r.second); }
    size_ = size;
}

bool GlyphGuard::missing(uint32_t cp) const {
    long a = 0, b = static_cast<long>(lo_.size()) - 1;
    while (a <= b) {
        const long m = (a + b) / 2;
        if (cp < lo_[m]) b = m - 1;
        else if (cp > hi_[m]) a = m + 1;
        else return true;
    }
    return false;
}

bool GlyphGuard::bad(const std::string & text) const {
    std::lock_guard<std::mutex> lk(mu_);
    if (lo_.empty()) return false;
    bool high = false;
    for (unsigned char c : text) if (c >= 0xE2 && c <= 0xF4) { high = true; break; }
    if (!high) return false;   // 码位都在 U+2000 以下：清单不管这一段
    std::vector<uint32_t> cps;
    if (!utf8_decode(text, cps)) {
        // Lua 版在解码出错前逐个检查，出错即判为画不出
        return true;
    }
    for (uint32_t cp : cps) if (cp >= 0x2000 && missing(cp)) return true;
    return false;
}

int GlyphGuard::count() const {
    std::lock_guard<std::mutex> lk(mu_);
    return static_cast<int>(lo_.size());
}

}  // namespace suzu::logic
