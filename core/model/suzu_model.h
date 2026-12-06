// Suzu 模型的推理层：封装 llama.cpp，提供“上文预解码”和“候选打分”两个操作。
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
#include <future>
#include <memory>
#include <string>
#include <vector>

#include "model/vocab.h"

struct llama_model;
struct llama_context;
struct llama_batch;
struct ggml_threadpool;

namespace suzu {

struct ModelOptions {
    bool identify_model = false;
    std::string model_path;
    std::string vocab_path;
    int n_threads = 4;
    int max_candidates = 16;     // 一次最多打分的候选数
    int gen_beam = 0;            // 候选生成每层最多展开的节点数（0 = 不生成）；序列池按 2 倍预留
    int context_slots = 2;       // 缓存几条上文
    int candidate_max_chars = 12;
    bool repack = false;         // llama.cpp 的 CPU 权重重排（更快一些，但权重变成私有内存）
    // 以下用于对照测量，正常使用保持默认
    bool share_prefix = true;    // false = 每个候选单独解码（旧核心的做法）
    bool incremental = true;     // false = 上文每次从头解码
    bool kv_unified = true;      // KV 缓存在各序列间共享存储（序列复制只是打标记，不搬数据）
    bool persistent_threads = true;   // 常驻线程池；false = llama.cpp 默认，每次解码临时建线程再销毁
    int poll = 0;                // 常驻线程池做完一批后自旋等待的程度（0~100）。0 = 立即睡眠：省电，实测延迟不变
    int small_batch_threads = 4;      // 小批量使用的线程数（<= 0 或 >= n_threads 时不切换，始终用 n_threads）
    int small_batch_max_tokens = 4;   // 单次解码 token 数不超过此阈值时切到 small_batch_threads
};

// 一次操作的计时与计数（只含数字）
struct DecodeStats {
    double ctx_ms = 0;           // 上文解码耗时（命中缓存为 0）
    double cand_ms = 0;          // 候选解码耗时
    int ctx_tokens = 0;          // 本次实际解码的上文字数
    int cand_tokens = 0;         // 本次实际解码的候选字数
    int decode_calls = 0;
    bool ctx_hit = false;        // 上文完全命中缓存
    bool ctx_partial = false;    // 上文部分命中（只解码了新增的字）
};

struct ModelIdentity {
    std::string name;
    int layers = 0;
    int vocab_size = 0;
    std::shared_future<std::string> hash;
};

class SuzuModel {
public:
    // 加载模型与词表。失败返回空指针，err 里写原因（只含路径与数字）。
    static std::unique_ptr<SuzuModel> load(const ModelOptions & opt, std::string * err);
    ~SuzuModel();
    SuzuModel(const SuzuModel &) = delete;
    SuzuModel & operator=(const SuzuModel &) = delete;

    const Vocab & vocab() const { return vocab_; }
    const ModelOptions & options() const { return opt_; }
    int n_ctx_train() const { return n_ctx_train_; }
    const ModelIdentity & identity() const { return identity_; }

    // 按当前批次 token 数选择本次解码的线程数（不超过线程池上限 opt.n_threads）
    static int select_threads(const ModelOptions & opt, int n_tokens);

    // 确保这条上文的 KV 与末位 logits 已在缓存里。ctx 须为 Vocab::encode_context 的结果（非空）。
    bool prepare(const TokenSeq & ctx, DecodeStats * st);

    // 已缓存（完全命中）的上文
    bool has_context(const TokenSeq & ctx) const;

    // 给候选打分：out[i] 为候选 i 的对数概率和。失败返回 false（缓存会被清空，下次自愈）。
    bool score(const TokenSeq & ctx, const std::vector<TokenSeq> & cands, std::vector<double> * out, DecodeStats * st);

    // 候选生成：在 words 组成的前缀树上逐层解码，每层只展开对数概率最高的 beam 个节点（束搜索，beam 不超过 gen_beam）。
    // 被展开节点的所有子节点都会得到分数，因此两字词等于“只展开前 beam 个首字，其下的词全部打分”。
    // out[i] 为词 i 的对数概率和；没有展开到的词为 kNotReached。失败返回 false（缓存会被清空，下次自愈）。
    static constexpr double kNotReached = -1e30;
    bool generate(const TokenSeq & ctx, const std::vector<TokenSeq> & words, int beam, std::vector<double> * out,
                  DecodeStats * st);

    // 打分与生成共用一次解码（同一键的第一阶段）：两者的前缀合成一棵树，同一个前缀只解码一次。
    // 结果与分别调用 score、generate 相同：生成仍按束宽逐层只展开最好的节点，只因原生打分而解码到的词不算生成结果。
    bool score_generate(const TokenSeq & ctx, const std::vector<TokenSeq> & cands, const std::vector<TokenSeq> & words,
                        int beam, std::vector<double> * score_out, std::vector<double> * gen_out, DecodeStats * st);

    // 词图整句：多组“前文 + 词”一起打分。各组前文放进前文池（与上文槽分开，最近用过的若干条），新前文从池里或上文槽里
    // 公共前缀最长的一条复制 KV（共享存储下只是打标记），只解码多出来的字；所有前文的新增字合成一次解码，
    // 所有组的词再按层合成批次。out[g][i] 为组 g 的词 i 的对数概率和，口径与 score 相同（批次组成不同，浮点可能有细微差别）。
    // 要求共享 KV 存储；失败返回 false（缓存会被清空，下次自愈）
    struct ScoreGroup {
        const TokenSeq * prefix;
        const std::vector<TokenSeq> * words;
    };
    bool supports_groups() const { return opt_.kv_unified && !pool_seqs_.empty(); }
    bool score_groups(const std::vector<ScoreGroup> & groups, std::vector<std::vector<double>> * out, DecodeStats * st);

    // 丢弃全部缓存的上文
    void reset();

    // 取消与进展：解码过程中 llama.cpp 每算完一个计算图节点回调一次，回调里给 beats 加一（进展心跳），
    // flag 为 true 时中止本次解码（本次打分或生成以失败返回）。两个指针都可为空，须比本对象活得久
    void set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats);

private:
    SuzuModel() = default;
    ModelIdentity identity_;

    struct ContextSlot {
        int seq = 0;
        TokenSeq tokens;
        std::vector<float> logits;   // 上文末位的 logits
        uint64_t last_use = 0;
        bool valid = false;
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
    int decode_batch(const llama_batch & batch);

    ModelOptions opt_;
    Vocab vocab_;
    llama_model * model_ = nullptr;
    llama_context * ctx_ = nullptr;
    ggml_threadpool * pool_ = nullptr;
    int active_threads_ = 0;
    int n_vocab_ = 0;
    int n_ctx_train_ = 0;
    const std::atomic<bool> * abort_flag_ = nullptr;
    std::atomic<uint64_t> * beats_ = nullptr;
    std::vector<ContextSlot> slots_;
    std::vector<int> free_seqs_;
    uint64_t tick_ = 0;
};

}  // namespace suzu
