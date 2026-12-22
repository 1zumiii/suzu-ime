// 降频：用户按降频键的词排完后不早于指定的位次。过滤器先把它往后放，重排按分数又会提上来，所以排完再放一次
#pragma once

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

#include "logic/candidate.h"

namespace suzu::logic {

// native：重排之前的候选，带降频标记。重排可能新加同文字的候选，按文字对
inline std::vector<Cand> keep_demoted(std::vector<Cand> ranked, const std::vector<Cand> & native) {
    std::unordered_map<std::string, size_t> low;
    for (const auto & c : native) if (c.not_before > 0) low.emplace(c.text, static_cast<size_t>(c.not_before));
    if (low.empty()) return ranked;
    std::vector<Cand> out, held;
    out.reserve(ranked.size());
    const auto release = [&](bool all) {
        for (auto it = held.begin(); it != held.end();) {
            if (!all && out.size() < low[it->text]) { ++it; continue; }
            out.push_back(std::move(*it));
            it = held.erase(it);
        }
    };
    for (auto & c : ranked) {
        const auto it = low.find(c.text);
        if (it != low.end() && !c.pinned && out.size() < it->second) {
            held.push_back(std::move(c));
            continue;
        }
        out.push_back(std::move(c));
        if (!held.empty()) release(false);
    }
    release(true);
    return out;
}

}  // namespace suzu::logic
