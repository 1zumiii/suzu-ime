#include "runtime/refine_stage.h"

#include <algorithm>
#include <cmath>

namespace suzu {

std::vector<size_t> refine_pick(const std::vector<double> & scores, const std::vector<char> & usable,
                                const RefineOptions & opt) {
    std::vector<size_t> order(scores.size());
    for (size_t i = 0; i < order.size(); i++) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return scores[a] > scores[b]; });
    order.erase(std::remove_if(order.begin(), order.end(), [&](size_t i) { return !usable[i]; }), order.end());
    if (order.size() < 2 || opt.top < 2 || scores[order[0]] - scores[order[1]] > opt.margin) return {};
    if (order.size() > (size_t)opt.top) order.resize((size_t)opt.top);
    return order;
}

void refine_merge(const std::vector<size_t> & picked, const std::vector<double> & refined, double weight,
                  std::vector<double> * scores) {
    if (picked.empty() || refined.size() != picked.size()) return;
    std::vector<double> v(picked.size());
    for (size_t j = 0; j < picked.size(); j++) v[j] = (1 - weight) * (*scores)[picked[j]] + weight * refined[j];
    const double shift = (*scores)[picked[0]] - *std::max_element(v.begin(), v.end());
    for (size_t j = 0; j < picked.size(); j++) (*scores)[picked[j]] = v[j] + shift;
}

void RefineStage::see(const SeenText & seen) {
    const std::u32string text = utf8_to_u32(seen.text);
    if (!text.empty()) track_.sync(text, seen.at);
}

bool RefineStage::step() {
    if (track_.pending() == 0) return false;
    if (!track_.read(kStep)) return false;
    if (track_.pending() > 0) return true;
    r_->maintain();
    return false;
}

RefineStage::Outcome RefineStage::refine(const SeenText & seen, const std::vector<std::string> & cands,
                                         const std::vector<char> & oov, std::vector<double> * scores) {
    if (seen.text.empty() || scores->size() != cands.size()) return Outcome::Skipped;
    see(seen);
    std::vector<std::vector<int>> ids(cands.size());
    std::vector<char> usable(cands.size(), 0);
    std::vector<size_t> missing;
    size_t anchor = cands.size();
    for (size_t i = 0; i < cands.size(); i++) {
        for (size_t p = 0; p < cands[i].size();) {
            size_t n = 1;
            while (p + n < cands[i].size() && ((unsigned char)cands[i][p + n] & 0xC0) == 0x80) n++;
            ids[i].push_back(r_->id(std::string_view(cands[i]).substr(p, n)));
            p += n;
        }
        if (ids[i].empty() || std::find(ids[i].begin(), ids[i].end(), Refiner::kUnknown) != ids[i].end()) continue;
        if (i < oov.size() && oov[i]) {
            missing.push_back(i);
        } else {
            usable[i] = 1;
            if (anchor == cands.size() || (*scores)[i] > (*scores)[anchor]) anchor = i;
        }
    }
    auto picked = refine_pick(*scores, usable, opt_);
    // 领先幅度只适用于有分的候选。缺字时保留一个共同候选作参照，仍受 top 限制。
    if (!missing.empty() && opt_.top >= 2 && opt_.weight > 0) {
        if (picked.empty() && anchor < cands.size()) picked.push_back(anchor);
        const size_t limit = static_cast<size_t>(opt_.top);
        missing.resize(std::min(missing.size(), limit - (anchor < cands.size() ? 1 : 0)));
        if (picked.size() + missing.size() > limit) picked.resize(limit - missing.size());
        picked.insert(picked.end(), missing.begin(), missing.end());
    } else {
        missing.clear();
    }
    if (picked.empty()) return Outcome::Skipped;
    if (track_.pending() > kStep) return Outcome::Warming;
    std::vector<std::vector<int>> words;
    for (size_t i : picked) words.push_back(std::move(ids[i]));
    std::vector<int> rest;
    std::vector<double> r;
    if (!track_.take_rest(&rest)) return Outcome::Skipped;
    if (!r_->score(rest, words, &r) || r.size() != picked.size()) {
        track_.forget();   // 停在半途，记忆不可信
        return Outcome::Skipped;
    }
    if (std::any_of(r.begin(), r.end(), [](double s) { return !std::isfinite(s) || s <= -1e9; }))
        return Outcome::Skipped;
    // 共同候选仍按原规则融合。用它们的最高分对齐两边的尺度，避免把 <unk> 算进加权和。
    const size_t common = picked.size() - missing.size();
    const double shift = common ? (*scores)[anchor] - *std::max_element(r.begin(), r.begin() + common) : 0;
    for (size_t j = 0; j < missing.size(); j++) (*scores)[missing[j]] = r[common + j] + shift;
    picked.resize(common);
    r.resize(common);
    if (common > 1) refine_merge(picked, r, opt_.weight, scores);
    return Outcome::Done;
}

}  // namespace suzu
