// 调度层看到的模型接口：单个模型（SuzuModel）与两个模型的组合（FusedModel）都实现它。
// 调度层只通过它打分、生成与预解码，不关心背后是一个还是两个模型。
// 与 SuzuModel 一样单线程、不加锁：只由调度层的工作线程使用。
#pragma once

#include <atomic>
#include <cstdint>
#include <future>
#include <string>
#include <vector>

#include "model/vocab.h"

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
    int prefix_pool = 0;              // 词图前文池条数（<= 0 用默认 kPrefixPool；纠错上下文可收紧）
    int compact_prefix_max = 0;       // > 0 时按该前文上限推导 unified KV 与 batch 大小（用于纠错独立上下文）
    bool use_gpu = false;             // 硬件加速（ime-188）：权重与计算放到 gpu_probe() 选中的独显上；没有可用独显时加载失败
    const std::atomic<bool> * cancel = nullptr;   // 后台加载/预热时的取消标志：非空且为 true 时尽早中止 warmup 与测速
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

// 词图整句：一组“前文 + 词”
struct ScoreGroup {
    const TokenSeq * prefix;
    const std::vector<TokenSeq> * words;
};

class Scorer {
public:
    virtual ~Scorer() = default;

    virtual const Vocab & vocab() const = 0;
    virtual const ModelOptions & options() const = 0;
    virtual int n_ctx_train() const = 0;
    virtual const ModelIdentity & identity() const = 0;

    // 各操作的含义见 SuzuModel 的同名函数；组合时分数是各模型分数的加权和
    virtual bool prepare(const TokenSeq & ctx, DecodeStats * st) = 0;
    virtual bool has_context(const TokenSeq & ctx) const = 0;
    virtual bool score(const TokenSeq & ctx, const std::vector<TokenSeq> & cands, std::vector<double> * out,
                       DecodeStats * st) = 0;
    virtual bool generate(const TokenSeq & ctx, const std::vector<TokenSeq> & words, int beam, std::vector<double> * out,
                          DecodeStats * st) = 0;
    virtual bool score_generate(const TokenSeq & ctx, const std::vector<TokenSeq> & cands,
                                const std::vector<TokenSeq> & words, int beam, std::vector<double> * score_out,
                                std::vector<double> * gen_out, DecodeStats * st) = 0;
    virtual bool supports_groups() const = 0;
    virtual bool score_groups(const std::vector<ScoreGroup> & groups, std::vector<std::vector<double>> * out,
                              DecodeStats * st) = 0;
    virtual void reset() = 0;
    virtual void set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats) = 0;
};

}  // namespace suzu
