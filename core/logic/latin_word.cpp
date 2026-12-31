#include "logic/latin_word.h"

#include <algorithm>

#include "logic/utf8.h"

namespace suzu::logic {

std::optional<double> latin_word_score(AiBackend & llm, const std::string & context, const std::string & word, const UnifiedParams & p) {
    std::string low = word;
    for (char & c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c | 0x20);
    const auto list = llm.meanings(low);
    if (list.empty()) return p.lu;
    std::vector<std::string> ask;
    for (const auto & m : list) ask.push_back(m.first);
    if (ask.size() == 1) ask.push_back(ask[0] == "的" ? "了" : "的");   // 至少两个才打分
    const ScoreOutcome o = llm.score(context, ask, false);
    if (!o.ok) return std::nullopt;
    std::optional<double> best;
    for (const auto & [text, usage] : list) {
        const auto it = o.scores.find(text);
        if (it == o.scores.end() || !(it->second > -1e9)) continue;
        const double s = it->second + p.lk * usage + p.lc;
        if (!best || s > *best) best = s;
    }
    return best ? best : std::optional<double>(p.lu);
}

bool gate_beside_latin(std::vector<int> & order, const std::vector<int> & base_order, const std::vector<bool> & latin,
                       const std::vector<Feat> & feats, const UnifiedParams & p, double lam, double gate, GateTrace * trace) {
    // 门控也只能移动参与重排的中文候选。
    const auto movable = [&](int i) { return !latin[i] && !feats[i].oov; };
    std::vector<int> han;
    for (int i : order) if (movable(i)) han.push_back(i);
    const auto base = std::find_if(base_order.begin(), base_order.end(), movable);
    if (base == base_order.end() || !unified_gate_top(han, *base, feats, p, lam, gate, trace)) return false;
    auto next = han.begin();
    for (int & i : order) if (movable(i)) i = *next++;
    return true;
}

}  // namespace suzu::logic
