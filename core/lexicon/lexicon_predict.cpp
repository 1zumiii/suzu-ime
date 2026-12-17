// 联想的候选池（Lexicon::predict_pool）
#include <algorithm>
#include <iterator>
#include <string>
#include <unordered_map>

#include "lexicon/lexicon.h"

namespace suzu {

std::vector<PredictWord> Lexicon::predict_pool(size_t max_multi, int max_chars, const ModelBinding * b) const {
    std::vector<PredictWord> out;
    if (!b || b->lexicon_id_ != id_) return out;
    max_chars = std::clamp(max_chars, 1, kLatticeMaxChars);
    // 同字形的多条读音只留词频最大的一条
    std::unordered_map<std::string, size_t> seen;
    std::vector<PredictWord> singles, multi;
    for (const LatWord & w : lat_words_) {
        if (w.n < 1 || w.n > max_chars) continue;
        const uint16_t * c = &lat_toks_[w.tok_off];
        std::string text;
        for (int i = 0; i < w.n; i++) text += token_text_[c[i]];
        auto & bucket = w.n == 1 ? singles : multi;
        auto it = seen.find(text);
        if (it != seen.end()) {
            auto & dst = (w.n == 1 ? singles : multi)[it->second];
            dst.weight = std::max(dst.weight, w.weight);
            continue;
        }
        PredictWord p;
        if (!b->encode_chars(c, w.n, &p.tokens)) continue;
        p.text = std::move(text);
        p.weight = w.weight;
        seen.emplace(p.text, bucket.size());
        bucket.push_back(std::move(p));
    }
    auto by_weight = [](const PredictWord & x, const PredictWord & y) { return x.weight > y.weight; };
    if (multi.size() > max_multi) {
        std::partial_sort(multi.begin(), multi.begin() + (long)max_multi, multi.end(), by_weight);
        multi.resize(max_multi);
    }
    out = std::move(singles);
    out.insert(out.end(), std::make_move_iterator(multi.begin()), std::make_move_iterator(multi.end()));
    std::stable_sort(out.begin(), out.end(), by_weight);
    return out;
}

std::vector<PredictWord> LexiconSnapshot::predict_pool(size_t max_multi, int max_chars) const {
    return lex_->predict_pool(max_multi, max_chars, model_.get());
}

}  // namespace suzu
