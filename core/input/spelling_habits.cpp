#include "input/spelling_habits.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace suzu::input {

namespace fs = std::filesystem;
namespace sp = logic::spelling;

namespace {

constexpr char kHeader[] = "# suzu-spelling-habits 1";
constexpr double kPrior = 50;      // 初值相当于多少次的观察
constexpr double kKeep = 4000;     // 计数超过它就减半，跟上习惯的变化

}  // namespace

const PairCosts & default_pair_costs() {
    static const PairCosts v = [] {
        PairCosts c{};
        for (size_t i = 0; i < c.size(); i++) c[i] = sp::shorter(static_cast<sp::Pair>(i)) ? -3.5f : -4.5f;   // 少打一个字母比多打常见
        return c;
    }();
    return v;
}

void Typed::add(const Typed & o) {
    syllables.insert(syllables.end(), o.syllables.begin(), o.syllables.end());
    slips.insert(slips.end(), o.slips.begin(), o.slips.end());
}

void SpellingHabits::refresh(size_t i) {
    const double p0 = std::exp(static_cast<double>(default_pair_costs()[i]));
    const Count & c = counts_[i];
    costs_[i] = static_cast<float>(std::log((c.slipped + kPrior * p0) / (c.tried + kPrior)));
}

void SpellingHabits::learn(const Typed & t, uint32_t enabled, int times) {
    uint32_t changed = 0;
    for (const auto & s : t.syllables) {
        const uint32_t could = sp::possible(s) & enabled;
        for (size_t i = 0; i < counts_.size(); i++) if (could >> i & 1) counts_[i].tried += times;
        changed |= could;
    }
    for (uint8_t i : t.slips) if (i < counts_.size() && (enabled >> i & 1)) counts_[i].slipped += times;
    for (size_t i = 0; i < counts_.size(); i++) {
        if (!(changed >> i & 1)) continue;
        Count & c = counts_[i];
        c.tried = std::max(c.tried, 0.0);
        c.slipped = std::clamp(c.slipped, 0.0, c.tried);
        if (c.tried > kKeep) { c.tried /= 2; c.slipped /= 2; }
        refresh(i);
    }
    if (changed) save();
}

bool SpellingHabits::open(const std::string & path) {
    path_ = path;
    counts_ = {};
    costs_ = default_pair_costs();
    unsaved_ = false;
    std::error_code ec;
    if (path.empty() || (!fs::exists(fs::u8path(path), ec) && !ec)) return true;
    std::ifstream in(fs::u8path(path), std::ios::binary);
    std::string line;
    if (in && in.peek() == std::ifstream::traits_type::eof()) return true;   // 空文件
    if (!std::getline(in, line) || line != kHeader) { path_.clear(); return false; }
    while (std::getline(in, line)) {
        std::istringstream f(line);
        std::string name;
        Count c;
        if (!(f >> name >> c.tried >> c.slipped) || !(c.tried >= 0 && c.tried <= kKeep && c.slipped >= 0 && c.slipped <= c.tried)) continue;
        for (size_t i = 0; i < counts_.size(); i++) if (name == sp::name(static_cast<sp::Pair>(i))) { counts_[i] = c; refresh(i); }
    }
    return true;
}

void SpellingHabits::save() {
    if (path_.empty()) return;
    unsaved_ = true;
    const fs::path file = fs::u8path(path_), next = fs::u8path(path_ + ".new");
    std::error_code ec;
    {
        std::ofstream out(next, std::ios::binary | std::ios::trunc);
        out << kHeader << '\n';
        for (size_t i = 0; i < counts_.size(); i++)
            if (counts_[i].tried > 0) out << sp::name(static_cast<sp::Pair>(i)) << '\t' << counts_[i].tried << '\t' << counts_[i].slipped << '\n';
        out.close();
        if (!out) { fs::remove(next, ec); return; }
    }
    fs::rename(next, file, ec);
    unsaved_ = static_cast<bool>(ec);
}

}  // namespace suzu::input
