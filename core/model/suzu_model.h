// Suzu 模型的推理层：在推理后端（infer/）之上提供“上文预解码”和“候选打分”两个操作。
//
// 这一层是单线程的、不加锁：同一时刻只能有一个调用者（由 runtime/ 的工作线程独占）。
// 上下层分工：本层只关心算得对、算得省；什么时候算、等多久、算不完怎么办，由 runtime/ 决定。
//
// 打分口径（与旧核心一致）：输入为 <bos> + 上文最后至多 30 个字 + 候选各字；
// 候选得分 = 各字对数概率之和（每个候选至多前 12 个字），越大越优。
//
// 省计算的两处做法：
//  - 上文缓存（ContextSlot）：保留若干条上文序列的 KV。新上文与某条缓存共享前缀时只解码新增的字；
//    第一阶段的上文与第二阶段的上文各占一条，互不覆盖。
//  - 候选前缀树（PrefixTree）：首字相同的候选共享解码。
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include "infer/infer.h"
#include "model/prefix_tree.h"
#include "model/scorer.h"
#include "model/vocab.h"

namespace suzu {

class SuzuModel : public Scorer {
public:
    // 加载模型与词表。失败返回空指针，err 里写原因（只含路径与数字）。
    static std::unique_ptr<SuzuModel> load(const ModelOptions & opt, std::string * err);

    struct ContextLayout {
        int slots = 0;
        int pool = 0;
        int seq_max = 0;
        int n_ctx = 0;
        int n_batch = 0;
    };
    static ContextLayout plan_context(const ModelOptions & opt, int n_ctx_train);
    SuzuModel(const SuzuModel &) = delete;
    SuzuModel & operator=(const SuzuModel &) = delete;

    const Vocab & vocab() const override { return vocab_; }
    const ModelOptions & options() const override { return opt_; }
    int n_ctx_train() const override { return n_ctx_train_; }
    const ModelIdentity & identity() const override { return identity_; }

    // 按当前批次 token 数选择本次解码的线程数（不超过线程池上限 opt.n_threads）
    static int select_threads(const ModelOptions & opt, int n_tokens);

    // 确保这条上文的 KV 与末位 logits 已在缓存里。ctx 须为 Vocab::encode_context 的结果（非空）。
    bool prepare(const TokenSeq & ctx, DecodeStats * st) override;

    // 已缓存（完全命中）的上文
    bool has_context(const TokenSeq & ctx) const override;

    // 给候选打分：out[i] 为候选 i 的对数概率和。失败返回 false（缓存会被清空，下次自愈）。
    bool score(const TokenSeq & ctx, const std::vector<TokenSeq> & cands, std::vector<double> * out, DecodeStats * st) override;

    // 候选生成：在 words 组成的前缀树上逐层解码，每层只展开对数概率最高的 beam 个节点（束搜索，beam 不超过 gen_beam）。
    // 被展开节点的所有子节点都会得到分数，因此两字词等于“只展开前 beam 个首字，其下的词全部打分”。
    // out[i] 为词 i 的对数概率和；没有展开到的词为 kNotReached。失败返回 false（缓存会被清空，下次自愈）。
    static constexpr double kNotReached = -1e30;
    bool generate(const TokenSeq & ctx, const std::vector<TokenSeq> & words, int beam, std::vector<double> * out,
                  DecodeStats * st) override;

    // 打分与生成共用一次解码（同一键的第一阶段）：两者的前缀合成一棵树，同一个前缀只解码一次。
    // 结果与分别调用 score、generate 相同：生成仍按束宽逐层只展开最好的节点，只因原生打分而解码到的词不算生成结果。
    bool score_generate(const TokenSeq & ctx, const std::vector<TokenSeq> & cands, const std::vector<TokenSeq> & words,
                        int beam, std::vector<double> * score_out, std::vector<double> * gen_out, DecodeStats * st) override;

    // 词图整句：多组“前文 + 词”一起打分。各组前文放进前文池（与上文槽分开，最近用过的若干条），新前文从池里或上文槽里
    // 公共前缀最长的一条复制 KV（共享存储下只是打标记），只解码多出来的字；所有前文的新增字合成一次解码，
    // 所有组的词再按层合成批次。out[g][i] 为组 g 的词 i 的对数概率和，口径与 score 相同（批次组成不同，浮点可能有细微差别）。
    // 要求共享 KV 存储；失败返回 false（缓存会被清空，下次自愈）
    using ScoreGroup = suzu::ScoreGroup;
    bool supports_groups() const override { return opt_.kv_unified && !pool_seqs_.empty(); }
    bool score_groups(const std::vector<ScoreGroup> & groups, std::vector<std::vector<double>> * out, DecodeStats * st) override;

    // 丢弃全部缓存的上文
    void set_prefix_epoch(uint64_t epoch) override {
        if (prefix_epoch_ == epoch) return;
        ctx_->clear_prefix_cache();
        prefix_epoch_ = epoch;
    }
    void reset() override;

    // 取消与进展：解码途中不断给 beats 加一（进展心跳），
    // flag 为 true 时中止本次解码（本次打分或生成以失败返回）。两个指针都可为空，须比本对象活得久
    void set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats) override;
    std::string gpu_note() const override { return ctx_ ? ctx_->gpu_note() : std::string(); }

    // 组合推理的候选生成：两个模型逐层解码同一棵前缀树，按 wa·lp_a + wb·lp_b 挑选展开的节点，
    // 等价于在加权和上做 generate 的束搜索。words 是组合词表的编号，树的形状只由它决定；to_a、to_b 映射到各自的词表。
    // run2 依次或同时执行两个函数（由调用方决定调度）。out[i] 为词 i 的加权和，没展开到的为 kNotReached
    using Run2 = std::function<void(const std::function<void()> &, const std::function<void()> &)>;
    static bool generate_pair(SuzuModel & a, SuzuModel & b, const TokenSeq & ctx_a, const TokenSeq & ctx_b,
                              const std::vector<TokenSeq> & words, const std::vector<Token> & to_a,
                              const std::vector<Token> & to_b, int beam, double wa, double wb, const Run2 & run2,
                              std::vector<double> * out, DecodeStats * st);

private:
    SuzuModel() = default;
    ModelIdentity identity_;

    struct ContextSlot {
        int seq = 0;
        TokenSeq tokens;
        std::vector<float> logits;   // 上文末位的 logits
        float peak = 0;              // 与 logits 配套的归一化项，见 infer::Row
        double lse = 0;
        uint64_t last_use = 0;
        bool valid = false;

        void keep(const infer::Row & r, int n_vocab) {
            logits.assign(r.logits, r.logits + n_vocab);
            peak = r.peak;
            lse = r.lse;
        }
        infer::Row row() const { return {logits.data(), peak, lse}; }
    };

    int ensure_context(const TokenSeq & ctx, DecodeStats * st);   // 返回槽位下标，失败 -1
    bool score_groups_chunk(const std::vector<ScoreGroup> & groups, size_t g0, size_t g1,
                            std::vector<std::vector<double>> * out, DecodeStats * st);

    // 词图前文池：每条占一个固定序列
    static constexpr int kPrefixPool = 16;
    static constexpr size_t kPrefixPerChunk = 4;   // 一轮至多解析几条前文（连同它们的来源不超过池的一半）
    std::vector<ContextSlot> pool_seqs_;
    // 候选用的序列数：打分至多 max_candidates 条同时存活，生成换层时父子两层至多 2 × 束宽条；共用一次解码时两者相加
    // 词图整句另加 kLatticeSeqs 条：一组至多 max_candidates 个词，每个词至多 8 字，按层展开时同时存活的序列不超过 16 × 7
    static constexpr int kLatticeSeqs = 112;
    int seq_pool() const { return std::max(2, opt_.max_candidates) + 2 * opt_.gen_beam + kLatticeSeqs; }
    int acquire_seq();
    void release_seq(int seq);
    // 整棵前缀树放进一批：每个没有待解码子节点的节点占一条序列（记进 owned），中间节点同属它下面的各条
    bool assign_tree_seqs(const PrefixTree & tree, std::vector<std::vector<int>> * seqs, std::vector<int> * owned);
    // 按各节点在批次里的位置取输出，从父节点往下累加对数概率（根的子节点须已填好）
    bool tree_scores(const PrefixTree & tree, const std::vector<int> & at, std::vector<double> * lp) const;
    int decode_batch(const infer::Batch & batch);
    bool init_context(std::string * err);

    ModelOptions opt_;
    Vocab vocab_;
    std::shared_ptr<infer::Weights> weights_;
    std::unique_ptr<infer::Session> ctx_;   // 先于权重释放
    uint64_t prefix_epoch_ = 0;
    int n_vocab_ = 0;
    int n_ctx_train_ = 0;
    const std::atomic<bool> * abort_flag_ = nullptr;
    std::vector<ContextSlot> slots_;
    std::vector<int> free_seqs_;
    uint64_t tick_ = 0;
};

}  // namespace suzu
