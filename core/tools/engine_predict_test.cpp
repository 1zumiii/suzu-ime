// suzu_engine_test 的联想检查（gen 场景调用）
#include <algorithm>
#include <cmath>

#include "model/vocab.h"
#include "tools/engine_test_util.h"

namespace engine_test {

// 候选池为词库里的全部词（2～3 字，测试词库没有单字），排序分 = 模型分 + 0.5·ln(词频) + 字数
void check_predict(Caller & c, const std::string & ctx) {
    auto p = c.e.predict(ctx, 3, 0);
    check("联想：返回 3 个词", p.status == ScoreStatus::Ok && p.words.size() == 3, suzu::score_reason(p.status));
    check("联想：池子是词库里可编码的 12 个词", p.matched == 12, std::to_string(p.matched));
    bool pdesc = true;
    for (size_t i = 1; i < p.scores.size(); i++) if (p.scores[i] > p.scores[i - 1]) pdesc = false;
    check("联想：按排序分降序", pdesc);
    auto nchars = [](const std::string & w) {
        int n = 0;
        for (size_t i = 0; i < w.size(); i += (size_t)std::max(1, suzu::Vocab::utf8_len((unsigned char)w[i]))) n++;
        return n;
    };
    if (p.status == ScoreStatus::Ok && !p.words.empty()) {
        auto sr = c.score(ctx, p.words);
        bool same = sr.ok;
        for (size_t i = 0; same && i < p.words.size(); i++) {
            auto it = c.last_scores.find(p.words[i]);
            const double want = it == c.last_scores.end() ? -1e30
                : it->second + 0.5 * std::log((double)*c.word_freq(p.words[i])) + (double)nchars(p.words[i]);
            if (std::fabs(want - p.scores[i]) > 1e-3) same = false;
        }
        check("联想：排序分与打分加先验一致", same, join(p.words, "|"));
    }
    auto p2 = c.e.predict(ctx, 3, 0);
    check("联想：同一上文第二次命中缓存", p2.status == ScoreStatus::Ok && p2.cache_hit && p2.words == p.words);
    check("联想：上文不足 2 个字为 no_context", c.e.predict("我", 3, 0).status == ScoreStatus::NoContext);
}

}  // namespace engine_test
