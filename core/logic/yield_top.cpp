#include "logic/yield_top.h"

#include <algorithm>

namespace suzu::logic {

namespace {

bool drop_badge(Cand & c, const std::string & badge) {
    const size_t at = badge.empty() ? std::string::npos : c.comment.rfind(badge);
    if (at == std::string::npos) return false;
    c.comment.erase(at > 0 && c.comment[at - 1] == ' ' ? at - 1 : at);
    return true;
}

}  // namespace

void settle_latin(std::vector<Cand> & cands, const std::string & input, const std::string & badge, bool leads, bool yields) {
    if (cands.size() < 2 || !has_letter(cands[0].text)) return;
    if (yields && cands[0].contested) {
        const auto zh = std::find_if(cands.begin() + 1, cands.end(), [&](const Cand & c) {
            return c.end == input.size() && !has_letter(c.text) && c.not_before == 0;
        });
        if (zh != cands.end()) std::rotate(cands.begin(), zh, zh + 1);
    } else if (leads && !badge.empty()) {
        for (size_t i = 1; i < cands.size(); i++) {
            if (!drop_badge(cands[i], badge)) continue;
            Cand & c = cands[0];
            c.comment = c.comment.empty() ? badge : c.comment + " " + badge;
            if (c.src >= 0) c.shadow = true;
            break;
        }
    }
}

Yielded yield_top(std::vector<Cand> & cands, const std::string & input, const std::string & badge, SessionState & st, bool on) {
    Yielded y;
    if (!on || cands.size() < 2 || cands[0].pinned || cands[0].end != input.size()) return y;
    y.raw_top = cands[0].text;
    auto r = shared().pairs.rival(input, y.raw_top);
    if (!r) return y;
    // 英文与中文（bug 与“不过”）要哪个看上文，不看总共选过几次；以前英文固定在首位，选它也没有记过数。只看连续改选与模型分差
    if (has_letter(r->word) != has_letter(y.raw_top)) r->count = r->top_count = 0;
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
    drop_badge(cands[0], badge);                 // AI 标说的是首选，让位后去掉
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
