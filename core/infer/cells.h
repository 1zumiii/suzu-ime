// KV 的登记：每个字占一格，序列是一串格子的编号。复制序列只是复制编号、给格子的引用计数加一，不搬数据。
// 各后端共用；格子里的内容由后端自己存。
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "infer/infer.h"
#include "infer/native/prefix_cache.h"

namespace suzu::nn {

// 一次解码的安排。要算的字按行排，命中前缀缓存的字不占行
struct Placement {
    std::vector<int> rows;                         // 行 → 批次里的第几个字
    std::vector<int32_t> cell, path, path_begin;   // 第 r 行的格子；它能看到的格子（按位置，含自己）
    std::vector<int> out_rows;                     // 要输出的行
    std::vector<int> out_of;                       // 批次里第 i 个字是第几个输出，不输出或命中缓存为 -1
    std::vector<PrefixCache::Hit> hits;            // 批次里第 i 个字命中的缓存，只留要输出的
    int last_output = -1;                          // 批次里最后一个要输出的字
    std::vector<int> placed;                       // 依次写进了哪些序列，撤销时用

    int size() const { return (int)rows.size(); }
};

class Cells {
public:
    // cache：记住算过的完整前缀，再遇到时直接用原来的格子和输出
    Cells(int seqs, int cells, bool cache = false)
        : seqs_((size_t)std::max(0, seqs)), refs_((size_t)std::max(0, cells), 0), tokens_(cache ? refs_.size() : 0) {}
    bool valid() const { return !seqs_.empty() && !refs_.empty(); }

    void clear_cache() {
        for (int c; (c = cache_.evict()) >= 0;) release(c);
    }
    void clear() {
        cache_.clear();
        for (auto & s : seqs_) s.clear();
        std::fill(refs_.begin(), refs_.end(), (uint16_t)0);
        lowest_free_ = 0;
    }
    // 用过的最高一格加一，缓存占着的也算
    int high() const {
        int n = (int)refs_.size();
        while (n > 0 && !refs_[(size_t)n - 1]) n--;
        return n;
    }
    void rm(int seq, int from) {
        auto & s = seqs_[(size_t)seq];
        while ((int)s.size() > std::max(0, from)) pop(s);
    }
    void cp(int src, int dst, int n) {
        if (src == dst) return;
        rm(dst, 0);
        const auto & s = seqs_[(size_t)src];
        const size_t count = n < 0 ? s.size() : std::min(s.size(), (size_t)n);
        auto & d = seqs_[(size_t)dst];
        d.assign(s.begin(), s.begin() + (long)count);
        for (int32_t c : d) refs_[(size_t)c]++;
    }

    // 给每个字分配格子，记下它的路径。失败时撤销已分配的
    bool place(const infer::Batch & batch, const infer::Meta & meta, Placement * p) {
        p->rows.clear(); p->cell.clear(); p->path.clear(); p->path_begin.assign(1, 0); p->out_rows.clear(); p->placed.clear();
        p->out_of.assign(batch.items.size(), -1);
        p->hits.assign(batch.items.size(), {});
        p->last_output = -1;
        for (size_t i = 0; i < batch.items.size(); i++) {
            const int c = place_one(batch, meta, i, p);
            if (c < 0) { undo(p); return false; }
            const auto & it = batch.items[i];
            const auto & path = seqs_[(size_t)batch.seqs[(size_t)it.seq_begin]];
            if (it.logits) p->last_output = (int)i;
            if (p->hits[i]) {
                if (!it.logits) p->hits[i].reset();
                continue;
            }
            p->rows.push_back((int)i);
            p->cell.push_back(c);
            p->path.insert(p->path.end(), path.begin(), path.end());
            p->path_begin.push_back((int32_t)p->path.size());
            if (it.logits) { p->out_of[i] = (int)p->out_rows.size(); p->out_rows.push_back(p->size() - 1); }
        }
        return true;
    }
    void undo(Placement * p) {
        for (; !p->placed.empty(); p->placed.pop_back()) pop(seqs_[(size_t)p->placed.back()]);
        p->out_of.clear();
        p->out_rows.clear();
        p->hits.clear();
        p->last_output = -1;
    }
    // 解码成功后记下有完整输出的前缀。output(k) 取第 k 个输出
    template<class Output>
    void remember(const Placement & p, int vocab, Output output) {
        if (tokens_.empty()) return;
        for (size_t k = 0; k < p.out_rows.size(); k++) {
            const size_t r = (size_t)p.out_rows[k];
            key_.clear();
            for (int j = p.path_begin[r]; j < p.path_begin[r + 1]; j++) key_.push_back(tokens_[(size_t)p.path[(size_t)j]]);
            if (!cache_.insert(key_, p.cell[r], output(k), vocab)) continue;
            refs_[(size_t)p.cell[r]]++;
            if (cache_.over_limit()) release(cache_.evict());
        }
    }

private:
    // 第 i 个字用哪一格，并写进它的各条序列。命中缓存时用原来那一格。不合法或没有格子返回 -1
    int place_one(const infer::Batch & batch, const infer::Meta & meta, size_t i, Placement * p) {
        const auto & it = batch.items[i];
        if (it.n_seq <= 0 || it.seq_begin < 0 || (size_t)it.seq_begin + (size_t)it.n_seq > batch.seqs.size() ||
            it.token < 0 || it.token >= meta.n_vocab || it.pos < 0 || it.pos >= meta.n_ctx_train) return -1;
        for (int s = 0; s < it.n_seq; s++) {
            const int seq = batch.seqs[(size_t)(it.seq_begin + s)];
            if (seq < 0 || (size_t)seq >= seqs_.size() || (int)seqs_[(size_t)seq].size() != it.pos) return -1;   // 位置必须接着上一个字
        }
        if (!tokens_.empty()) {
            const auto & path = seqs_[(size_t)batch.seqs[(size_t)it.seq_begin]];
            // 共写的格子只能有一种历史，否则后续用第二条序列查缓存时会拿到第一条的 KV。
            for (int s = 1; s < it.n_seq; s++) {
                const auto & other = seqs_[(size_t)batch.seqs[(size_t)(it.seq_begin + s)]];
                if (!std::equal(path.begin(), path.end(), other.begin(),
                                [&](int a, int b) { return tokens_[(size_t)a] == tokens_[(size_t)b]; })) return -1;
            }
            key_.clear();
            for (int32_t c : path) key_.push_back(tokens_[(size_t)c]);
            key_.push_back(it.token);
            p->hits[i] = cache_.find(key_);
        }
        const int c = p->hits[i] ? p->hits[i]->cell : take();
        if (c < 0) return -1;
        if (!tokens_.empty()) tokens_[(size_t)c] = it.token;
        for (int s = 0; s < it.n_seq; s++) {
            const int seq = batch.seqs[(size_t)(it.seq_begin + s)];
            seqs_[(size_t)seq].push_back(c);
            refs_[(size_t)c]++;
            p->placed.push_back(seq);
        }
        return c;
    }
    // 取一个空格子。缓存不能挤占正在解码的容量，格子不足时先释放缓存的引用
    int take() {
        const int n = (int)refs_.size();
        while (lowest_free_ < n && refs_[(size_t)lowest_free_]) lowest_free_++;
        while (lowest_free_ >= n) {
            const int old = cache_.evict();
            if (old < 0) return -1;
            release(old);
        }
        return lowest_free_++;
    }
    void release(int c) {
        if (--refs_[(size_t)c] == 0) lowest_free_ = std::min(lowest_free_, c);
    }
    void pop(std::vector<int32_t> & s) {
        const int32_t c = s.back();
        s.pop_back();
        release(c);
    }

    std::vector<std::vector<int32_t>> seqs_;     // 序列 → 各位置的格子
    std::vector<uint16_t> refs_;                 // 格子被几条序列和缓存引用
    TokenSeq tokens_, key_;                      // 各格是什么字，不用缓存时为空
    PrefixCache cache_;
    int lowest_free_ = 0;                        // 比它小的格子都在用：格子总是从低处取，碰过的内存页最少
};

}  // namespace suzu::nn
