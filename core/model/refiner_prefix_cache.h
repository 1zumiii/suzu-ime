#pragma once

#include <algorithm>
#include <array>
#include <vector>

#include "model/refiner_weights.h"

namespace suzu::refiner_detail {

// 上文末尾的空位可以暂存候选分支，槽位按父在前、子在后排列。
// 新增上文、退回或切换设备前必须先处理或丢弃这些分支。
class RefinerBranches {
    struct Node { int parent, token, slot; };
    std::vector<Node> nodes_;
    static constexpr int kLimit = 12;

public:
    RefinerBranches() { nodes_.reserve(kBatch); }
    void clear() { nodes_.clear(); }
    int size() const { return static_cast<int>(nodes_.size()); }

    int find(int parent, int token) const {
        for (const auto & n : nodes_) {
            if (n.parent == parent && n.token == token) return n.slot;
        }
        return -1;
    }

    int child(int parent, int token, int start, std::vector<int> & ids, std::vector<int> & parents) {
        const int known = find(parent, token);
        if (known >= 0) return known;
        const int slot = start + static_cast<int>(ids.size());
        nodes_.push_back({parent, token, slot});
        parents[slot] = parent;
        ids.push_back(token);
        return slot;
    }

    void prepare(int root, const std::vector<std::vector<int>> & words, size_t begin, size_t end) {
        if (nodes_.empty()) return;
        bool shared = false;
        for (size_t i = begin; i < end; ++i) {
            const auto & w = words[i];
            // 保证即便没有共享前缀，单个长候选也能装进空批次。
            if (w.size() > static_cast<size_t>(kBatch + 1 - size())) return clear();
            if (w.size() > 1 && find(root, w.front()) >= 0) shared = true;
        }
        if (!shared) clear();
    }

    // 保留的分支不计入上文长度。返回本批需要额外写回的行数。
    int retain(int held, int available) {
        const int count = std::min({size(), kLimit, available});
        nodes_.resize(count);
        return count - held;
    }
};

// 只保存当前记忆下的输出分布和到达该前缀的累计分。换末字时无需重跑主干。
// 第 0 行留给根，其余按写入顺序轮换。最多 17 × 32 KiB，不复制完整记忆。
class RefinerPrefixCache {
    struct Row {
        std::vector<int> prefix;
        std::vector<float> logits;
        double sum, lse;
        float peak;

        double score(int token) const {
            return sum + (static_cast<double>(logits[token]) - peak - lse);
        }
    };
    std::array<Row, 17> rows_;
    size_t count_ = 0, next_ = 1;

public:
    RefinerBranches branches;
    void clear() { count_ = 0; next_ = 1; branches.clear(); }

    // 取最长的可用前缀，包括它预测的下一个字。
    size_t lookup(const std::vector<int> & word, double & score) const {
        if (!count_) return 0;
        const Row * best = &rows_[0];
        for (size_t i = 1; i < count_; ++i) {
            const auto & row = rows_[i];
            if (row.prefix.size() > best->prefix.size() && row.prefix.size() < word.size() &&
                std::equal(row.prefix.begin(), row.prefix.end(), word.begin())) {
                best = &row;
                if (row.prefix.size() + 1 == word.size()) break;
            }
        }
        const size_t depth = best->prefix.size();
        score = best->score(word[depth]);
        return depth + 1;
    }

    void save(const std::vector<int> & word, size_t depth, double sum,
              const float * logits, float peak, double lse) {
        const size_t i = depth ? next_ : 0;
        auto & row = rows_[i];
        row.prefix.assign(word.begin(), word.begin() + depth);
        row.logits.assign(logits, logits + kVocab);
        row.sum = sum;
        row.peak = peak;
        row.lse = lse;
        count_ = std::max(count_, i + 1);
        if (depth && ++next_ == rows_.size()) next_ = 1;
    }
};

}  // namespace suzu::refiner_detail
