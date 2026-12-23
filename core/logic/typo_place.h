// 误触纠错的结果放在第几位
#pragma once
#include <cstddef>
#include <limits>
#include <optional>

#include "logic/ai_backend.h"
#include "logic/candidate.h"

namespace suzu::logic {

struct TypoPlace {
    double ratio = 0;                 // 模型分差 / 纠错代价，没有分差时为无穷大
    std::optional<size_t> at;         // 0 排到首位，1 跟在首选后；空：不显示
};

// 两个分差取小的，只有一个时用它，都没有时直接放首位。把握不够大（不到 first）时不顶掉首位；
// 首位没有覆盖整段（covered 为假）时没有可保留的整段结果，仍放首位。
// 首位是打对了的词（typed_right），或用户给这串编码设了候选映射时，多大把握都不顶掉它：分差随上文变，否则同一个词时而在首位时而不在
inline bool typed_right(const Cand & head) {
    return head.type != "sentence" && head.base && head.base->slip == 0 && (head.exact || head.base->own > 0);
}
inline TypoPlace typo_place(const TypoOutcome & r, double show, double first, bool covered, bool right = false) {
    std::optional<double> margin = r.margin;
    if (r.head_margin && (!margin || *r.head_margin < *margin)) margin = r.head_margin;
    TypoPlace p;
    p.ratio = margin ? *margin / r.cost : std::numeric_limits<double>::infinity();
    if (p.ratio >= show) p.at = covered && (right || p.ratio < first) ? 1 : 0;
    return p;
}

}  // namespace suzu::logic
