#include "logic/yield_top.h"

#include <algorithm>

namespace suzu::logic {

Yielded yield_top(std::vector<Cand> & cands, const std::string & input, const std::string & badge, SessionState & st, bool on) {
    Yielded y;
    if (!on || cands.size() < 2 || cands[0].pinned || cands[0].end != input.size()) return y;
    y.raw_top = cands[0].text;
    const auto r = shared().pairs.rival(input, y.raw_top);
    if (!r) return y;
    const auto it = std::find_if(cands.begin() + 1, cands.end(), [&](const Cand & c) {
        return c.text == r->word && c.end == input.size() && c.type != "formula" && c.not_before == 0;
    });
    if (it == cands.end()) return y;
    std::optional<double> diff;
    if (st.rerank && st.rerank->score_input == input) {
        const auto & s = st.rerank->scores;
        const auto a = s.find(r->word), b = s.find(y.raw_top);
        if (a != s.end() && b != s.end()) diff = st.rerank->score_lam * (a->second - b->second);
    }
    if (!should_yield(*r, diff)) return y;
    std::string & note = cands[0].comment;       // AI 标说的是首选，让位后去掉
    const size_t at = badge.empty() ? std::string::npos : note.rfind(badge);
    if (at != std::string::npos) note.erase(at > 0 && note[at - 1] == ' ' ? at - 1 : at);
    std::rotate(cands.begin(), it, it + 1);
    if (st.rerank) st.rerank->by_model = false;
    y.moved = true;
    return y;
}

bool short_pinyin(const std::string & input) {
    if (input.size() < 2 || input.size() > 12) return false;
    const char first = input[0];
    if (first < 'a' || first > 'z' || first == 'i' || first == 'u' || first == 'v') return false;
    return std::all_of(input.begin() + 1, input.end(), [](char c) { return (c >= 'a' && c <= 'z') || c == '\''; });
}

}  // namespace suzu::logic
