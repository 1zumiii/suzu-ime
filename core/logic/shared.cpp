#include "logic/shared.h"

#include <cmath>

#include "logic/clock.h"
#include "logic/files.h"

namespace suzu::logic {

Shared & shared() {
    static Shared s;
    return s;
}

namespace {
constexpr double kFreqTau = 200;
}

void SessionFreq::bump(const std::string & w) {
    tick_++;
    E & e = m_[w];
    e.d = 1 + e.d * std::exp(static_cast<double>(e.t - tick_) / kFreqTau);
    e.t = tick_;
}

double SessionFreq::eff(const std::string & w) const {
    auto it = m_.find(w);
    if (it == m_.end() || it->second.d <= 0) return 0;
    return it->second.d * std::exp(static_cast<double>(it->second.t - tick_) / kFreqTau);
}

void SessionFreq::clear() { m_.clear(); tick_ = 0; }

void WeirdWords::load(const std::string & user_dir, bool force) {
    const int64_t now = now_sec();
    if (!force && loaded_ && now - ts_ < 3) return;
    loaded_ = true;
    ts_ = now;
    if (user_dir.empty()) return;
    std::vector<std::string> lines;
    std::unordered_set<std::string> set;
    if (read_lines(user_dir + "/weird_words.tsv", lines)) {
        for (const auto & line : lines) {
            // ^([^\t\r\n]+)
            size_t i = 0;
            while (i < line.size() && line[i] != '\t' && line[i] != '\r' && line[i] != '\n') i++;
            if (i > 0) set.insert(line.substr(0, i));
        }
    }
    set_ = std::move(set);
}

}  // namespace suzu::logic
