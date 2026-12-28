// 组合推理（Pleroma）：两个独立模型对同一批候选打分，按用户给的权重加权求和。
//
// 融合口径与 ime-148 的离线评测一致：S = wa·S_a + wb·S_b，S 是候选各字对数概率之和（原始分数，不做归一化与温度校准；
// 离线对比过 log-softmax、概率加权、名次融合与温度校准，原始分数加权最好或持平）。wa + wb = 1。
// 含任一模型词表外字的候选记为无效：组合词表把只有一方认识的字标为 is_unknown，由调度层按无效分处理。
//
// 打分、整句词图与候选生成都在加权和上做（加权和对每个字可加，词图与生成的束搜索因此直接按融合分展开）。
// 两个模型的权重文件、上文缓存（KV）与计算状态各自独立；共享的是调度层的队列、结果缓存、词表映射与词典索引。
// 双视角：上文里的英文两个模型都不认识。组合里恰有一个 PG200 时，它看到的是英文的中文意思，另一个照旧看原文，
// 不增加推理次数。只对测过的 PG200 启用（2026-12-27 真实选词 2,287 次：83.8% → 85.3%，两边都换则没有收益）。
// 权重为 0 的模型不在这里：调度层此时只加载另一个模型，走单模型路径。
#pragma once

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "model/suzu_model.h"

namespace suzu {

class FusedModel : public Scorer {
public:
    // parallel：两个模型在两个线程上同时算（各自的线程池），否则依次算
    // meanings：英文词 → 中文意思（en_gloss），供双视角用；为空则两个模型看同样的上文
    using Meanings = std::unordered_map<std::string, std::vector<std::string>>;
    static std::unique_ptr<FusedModel> create(std::shared_ptr<SuzuModel> a, std::shared_ptr<SuzuModel> b, bool parallel,
                                              std::string * err, const Meanings * meanings = nullptr);
    ~FusedModel() override;

    // 模型 a 的权重（0 < wa < 1，b 为 1 − wa）。只在工作线程上、两次操作之间调用
    void set_weight_a(double wa);
    double weight_a() const { return wa_; }
    bool parallel() const { return helper_.joinable(); }
    const SuzuModel & model_a() const { return *a_; }
    const SuzuModel & model_b() const { return *b_; }

    const Vocab & vocab() const override { return vocab_; }
    const ModelOptions & options() const override { return a_->options(); }
    int n_ctx_train() const override { return std::min(a_->n_ctx_train(), b_->n_ctx_train()); }
    const ModelIdentity & identity() const override { return identity_; }

    bool prepare(const TokenSeq & ctx, DecodeStats * st) override;
    bool has_context(const TokenSeq & ctx) const override;
    bool score(const TokenSeq & ctx, const std::vector<TokenSeq> & cands, std::vector<double> * out,
               DecodeStats * st) override;
    bool generate(const TokenSeq & ctx, const std::vector<TokenSeq> & words, int beam, std::vector<double> * out,
                  DecodeStats * st) override;
    bool score_generate(const TokenSeq & ctx, const std::vector<TokenSeq> & cands, const std::vector<TokenSeq> & words,
                        int beam, std::vector<double> * score_out, std::vector<double> * gen_out,
                        DecodeStats * st) override;
    bool supports_groups() const override { return a_->supports_groups() && b_->supports_groups(); }
    bool score_groups(const std::vector<ScoreGroup> & groups, std::vector<std::vector<double>> * out,
                      DecodeStats * st) override;
    void set_prefix_epoch(uint64_t epoch) override {
        a_->set_prefix_epoch(epoch);
        b_->set_prefix_epoch(epoch);
    }
    void reset() override;
    void set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats) override;
    std::string gpu_note() const override {
        const std::string a = a_->gpu_note(), b = b_->gpu_note();
        return a.empty() && b.empty() ? std::string() : "A " + a + "; B " + b;
    }

private:
    FusedModel() = default;
    TokenSeq to_a(const TokenSeq & t) const { return map_seq(t, map_a_, ident_a_, view_a_); }
    TokenSeq to_b(const TokenSeq & t) const { return map_seq(t, map_b_, ident_b_, view_b_); }
    // view：英文词专用编号 − 词表大小 → 换成的编号（首字母带整个词的意思，其余字母为空）；空表按 <unk>
    using View = std::vector<TokenSeq>;
    TokenSeq map_seq(const TokenSeq & t, const std::vector<Token> & m, bool ident, const View & view) const;
    void set_view(const Meanings & meanings);
    std::vector<TokenSeq> to_a(const std::vector<TokenSeq> & v) const;
    std::vector<TokenSeq> to_b(const std::vector<TokenSeq> & v) const;
    // 两个模型各算一份：并行时 fb 交给常驻的辅助线程，fa 在当前线程上算，两者都完成才返回
    void run2(const std::function<void()> & fa, const std::function<void()> & fb);
    void merge_stats(const DecodeStats & sa, const DecodeStats & sb, DecodeStats * st) const;
    void helper_main();

    std::shared_ptr<SuzuModel> a_, b_;
    Vocab vocab_;
    std::vector<Token> map_a_, map_b_;
    View view_a_, view_b_;
    bool ident_a_ = false, ident_b_ = false;   // 映射是恒等的（同一份词表），省掉复制
    double wa_ = 0.5, wb_ = 0.5;
    ModelIdentity identity_;

    std::thread helper_;
    std::mutex mu_;
    std::condition_variable cv_;
    const std::function<void()> * task_ = nullptr;
    bool task_done_ = false;
    bool stop_ = false;
};

}  // namespace suzu
