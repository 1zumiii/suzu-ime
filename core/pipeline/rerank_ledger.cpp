#include "pipeline/rerank_ledger.h"

#include <utility>

namespace suzu::pipeline {

logic::Cand RerankLedger::record(Item && it) {
    logic::Cand c = it.cand;
    c.src = static_cast<int>(pulled_.size());
    const int menu = it.cand.src;
    pulled_.push_back({std::move(it.cand), menu, it.origin, std::move(it.genuine)});
    return c;
}

std::vector<Entry> RerankLedger::resolve(const std::vector<logic::Cand> & head) const {
    std::vector<Entry> out;
    out.reserve(head.size());
    const int k = static_cast<int>(pulled_.size());
    for (const auto & c : head) {
        if (c.src >= 0 && c.src < k) {
            Entry e = pulled_[static_cast<size_t>(c.src)];
            if (c.shadow) e.cand.comment = c.comment;
            out.push_back(std::move(e));
        } else {
            logic::Cand x = c;
            x.src = -1;
            out.push_back({std::move(x), -1, Origin::Suzu, {}});
        }
    }
    return out;
}

}  // namespace suzu::pipeline
