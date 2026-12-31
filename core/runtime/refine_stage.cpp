#include "runtime/refine_stage.h"

#include <algorithm>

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

bool RefineStage::run(const SeenText & seen, const std::vector<std::vector<int>> & words, std::vector<double> * out) {
    const std::u32string text = utf8_to_u32(seen.text);
    if (text.empty()) return false;
    const std::vector<int> ids = track_.sync(text, seen.at);
    if (ids.empty() && words.empty()) return true;
    if (r_->score(ids, words, out)) return true;
    track_.forget();   // 停在半途，记忆不可信
    return false;
}

void RefineStage::prepare(const SeenText & seen) {
    if (run(seen, {}, nullptr)) r_->maintain();
}

bool RefineStage::refine(const SeenText & seen, const std::vector<std::string> & cands, const std::vector<char> & oov,
                         std::vector<double> * scores) {
    if (seen.text.empty() || scores->size() != cands.size()) return false;
    std::vector<std::vector<int>> ids(cands.size());
    std::vector<char> usable(cands.size(), 1);
    for (size_t i = 0; i < cands.size(); i++) {
        for (size_t p = 0; p < cands[i].size();) {
            size_t n = 1;
            while (p + n < cands[i].size() && ((unsigned char)cands[i][p + n] & 0xC0) == 0x80) n++;
            ids[i].push_back(r_->id(std::string_view(cands[i]).substr(p, n)));
            p += n;
        }
        if ((i < oov.size() && oov[i]) || ids[i].empty() ||
            std::find(ids[i].begin(), ids[i].end(), Refiner::kUnknown) != ids[i].end()) usable[i] = 0;
    }
    const std::vector<size_t> picked = refine_pick(*scores, usable, opt_);
    if (picked.empty()) return false;
    std::vector<std::vector<int>> words;
    for (size_t i : picked) words.push_back(std::move(ids[i]));
    std::vector<double> r;
    if (!run(seen, words, &r) || r.size() != picked.size()) return false;
    refine_merge(picked, r, opt_.weight, scores);
    return true;
}

}  // namespace suzu
