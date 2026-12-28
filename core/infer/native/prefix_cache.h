#pragma once

#include <list>
#include <memory>
#include <unordered_map>

#include "infer/infer.h"

namespace suzu::nn {

// 每个推理会话独占。键从位置 0 开始，哈希冲突时仍逐字核对。
// 每条记录持有 KV 格子的一份引用。命中的输出保留到下一次 decode，
// 即使本批后续插入的行把该记录淘汰，调用者仍能读取它。
class PrefixCache {
public:
    struct Entry {
        int cell;
        std::vector<float> logits;
        float peak;
        double lse;
    };
    using Hit = std::shared_ptr<const Entry>;

    Hit find(const TokenSeq & key) {
        auto it = index_.find(key);
        if (it == index_.end()) return {};
        order_.splice(order_.begin(), order_, it->second);
        return it->second->value;
    }

    // 只放有完整输出的节点，同一批里可能有多个完全相同的前缀。
    bool insert(const TokenSeq & key, int cell, infer::Row row, int vocab) {
        if (index_.find(key) != index_.end()) return false;
        auto entry = std::make_shared<Entry>();
        entry->cell = cell;
        entry->logits.assign(row.logits, row.logits + vocab);
        entry->peak = row.peak;
        entry->lse = row.lse;
        order_.push_front({key, std::move(entry)});
        index_.emplace(key, order_.begin());
        return true;
    }

    bool over_limit() const { return order_.size() > 128; }

    int evict() {
        if (order_.empty()) return -1;
        const auto & node = order_.back();
        const int cell = node.value->cell;
        index_.erase(node.key);
        order_.pop_back();
        return cell;
    }

    void clear() {
        index_.clear();
        order_.clear();
    }

private:
    struct Hash {
        size_t operator()(const TokenSeq & key) const noexcept {
            size_t h = 0;
            for (auto t : key) h = h * 1000003 + (size_t)t;
            return h;
        }
    };
    struct Node { TokenSeq key; Hit value; };
    std::list<Node> order_;
    std::unordered_map<TokenSeq, std::list<Node>::iterator, Hash> index_;
};

}  // namespace suzu::nn
