#include "model/prefix_tree.h"

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace suzu {

PrefixTree::PrefixTree(const std::vector<TokenSeq> & cands, int max_len, bool share) {
    nodes_.emplace_back();   // 根
    // (父节点, 字) -> 子节点。联想候选池有约 9 万个词、根下几千个单字，逐个扫 children 接近平方级（实测约 80 ms）；
    // 子节点仍按首次出现的顺序挂在 children 上，树的结构与线性查找时完全相同
    // 候选少时（普通打分几十个）照旧线性查找，省掉哈希表的分配
    const bool hashed = share && cands.size() >= 64;
    std::unordered_map<uint64_t, int> child_of;
    if (hashed) child_of.reserve(cands.size() * 2);
    auto key = [](int parent, Token t) { return (uint64_t)(uint32_t)parent << 32 | (uint32_t)t; };
    for (int ci = 0; ci < (int)cands.size(); ci++) {
        const TokenSeq & seq = cands[ci];
        int len = std::min((int)seq.size(), max_len);
        int cur = 0;
        for (int d = 0; d < len; d++) {
            int next = -1;
            if (hashed) {
                auto it = child_of.find(key(cur, seq[d]));
                if (it != child_of.end()) next = it->second;
            } else if (share) {
                for (int ch : nodes_[cur].children)
                    if (nodes_[ch].token == seq[d]) { next = ch; break; }
            }
            if (next < 0) {
                PrefixNode n;
                n.token = seq[d];
                n.parent = cur;
                n.depth = d + 1;
                next = (int)nodes_.size();
                nodes_.push_back(n);
                nodes_[cur].children.push_back(next);
                if (hashed) child_of.emplace(key(cur, seq[d]), next);
            }
            cur = next;
        }
        nodes_[cur].ends_here.push_back(ci);
        max_depth_ = std::max(max_depth_, len);
    }
}

int PrefixTree::decode_count() const {
    int n = 0;
    for (size_t i = 1; i < nodes_.size(); i++)
        if (!nodes_[i].children.empty()) n++;
    return n;
}

std::shared_ptr<const PrefixTree> shared_word_tree(const std::vector<TokenSeq> & words, int max_len) {
    constexpr size_t kCacheMinWords = 20000;   // 普通生成的词表上限是几千，只有联想候选池会走缓存
    if (words.size() < kCacheMinWords) return std::make_shared<const PrefixTree>(words, max_len, true);
    uint64_t h = 1469598103934665603ULL;   // FNV-1a，词之间加分隔
    auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ULL; };
    for (const auto & w : words) {
        for (Token t : w) mix((uint32_t)t);
        mix(0xFFFFFFFFFFULL);
    }
    static std::mutex mu;
    static std::shared_ptr<const PrefixTree> tree;
    static uint64_t tree_hash = 0;
    static size_t tree_size = 0;
    static int tree_len = 0;
    std::lock_guard<std::mutex> lk(mu);
    if (!tree || tree_hash != h || tree_size != words.size() || tree_len != max_len) {
        tree = std::make_shared<const PrefixTree>(words, max_len, true);
        tree_hash = h;
        tree_size = words.size();
        tree_len = max_len;
    }
    return tree;
}

}  // namespace suzu
