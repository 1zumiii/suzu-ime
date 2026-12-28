// 推理后端的接口：模型权重（Weights）、带 KV 的解码会话（Session）、线程池（Threads）。
//
// 上层（model/suzu_model.cpp）只通过这里解码，不接触具体实现。实现是自研引擎 infer/native/，只支持 Suzu 的两代模型。
//
// 与 SuzuModel 一样单线程、不加锁：同一个 Session 同一时刻只能有一个调用者。
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "model/vocab.h"

namespace suzu::infer {

struct Meta {
    std::string arch;
    std::string name;
    int n_vocab = 0;
    int n_ctx_train = 0;
    int n_layer = 0;
};

class Weights {
public:
    virtual ~Weights() = default;
    virtual const Meta & meta() const = 0;
};

struct LoadOptions {
    std::string path;
    FILE * file = nullptr;    // 非空时从这个句柄读（不接管所有权）：路径此时可能已指向替换后的文件
};

// 失败返回空指针，err 里写原因
std::shared_ptr<Weights> load_weights(const LoadOptions & opt, std::string * err);

class Threads {
public:
    virtual ~Threads() = default;
};

// 一次解码的输入：每个字有位置和所属序列（可以同时属于多条，KV 只存一份）
struct Batch {
    struct Item {
        Token token;
        int pos;
        int seq_begin;   // seqs 里的起点与个数
        int n_seq;
        bool logits;
    };
    std::vector<Item> items;
    std::vector<int> seqs;

    int size() const { return (int)items.size(); }
    void add(Token tok, int pos, int seq, bool logits) {
        items.push_back({tok, pos, (int)seqs.size(), 1, logits});
        seqs.push_back(seq);
    }
    void add(Token tok, int pos, const std::vector<int> & ss, bool logits) {
        items.push_back({tok, pos, (int)seqs.size(), (int)ss.size(), logits});
        seqs.insert(seqs.end(), ss.begin(), ss.end());
    }
};

// 一个位置的输出：logits 与 log-softmax 的归一化项。对数概率 = (logits[t] - peak) - lse
struct Row {
    const float * logits = nullptr;   // 到下一次 decode 之前有效；取不到时为空
    float peak = 0;
    double lse = 0;
};

struct SessionOptions {
    int seq_max = 1;
    int n_ctx = 0;            // KV 的格数（各序列共用）
    int n_batch = 0;
    bool kv_unified = true;
    int n_threads = 4;
    bool persistent_threads = true;
    int poll = 0;             // 线程池做完一批后自旋等待的程度（0~100）
    bool cache_prefixes = false;  // 在本会话内复用完整前缀及输出
    bool gpu = false;         // 有显卡且实测比 CPU 快时改用显卡（SUZU_VULKAN 构建）。先用 CPU，后台准备好再切换，结果逐位相同
};

class Session {
public:
    virtual ~Session() = default;

    // 0 为成功。失败（含被取消）后 KV 状态不可再用，调用方须 clear 或删掉用到的序列
    virtual int decode(const Batch & batch, int n_threads) = 0;
    // 上次成功解码中实际前向的行数。before >= 0 时只统计原批次前 before 行。
    virtual int decoded_rows(int before = -1) const = 0;
    // 批次里第 i 个字的输出（-1 为最后一个要输出的字）；该字没有要求输出时 logits 为空
    virtual Row row(int i) = 0;

    virtual void clear() = 0;
    virtual void clear_prefix_cache() = 0;  // 保留仍被上文序列引用的 KV
    // 删掉序列 seq 中位置 >= from 的部分
    virtual void seq_rm(int seq, int from) = 0;
    // 把 src 中位置 < n 的部分共享给空序列 dst（n < 0 为全部）。只打标记，不搬数据
    virtual void seq_cp(int src, int dst, int n) = 0;

    // 解码途中不断给 beats 加一；flag 为 true 时中止。指针都可为空，须比 Session 活得久
    virtual void set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats) = 0;
    virtual std::shared_ptr<Threads> threads() const = 0;
    // 显卡的使用情况，写日志用。没开时为空。与 decode 在同一线程上调用
    virtual std::string gpu_note() const { return {}; }
};

// 这个构建有没有显卡后端；有的话，这台机器上有没有能用的显卡（第一次调用会查询驱动，之后用缓存）
bool gpu_compiled();
bool gpu_available();

// share 非空时与别的 Session 共用线程池（不能同时解码）
std::unique_ptr<Session> new_session(std::shared_ptr<Weights> weights, const SessionOptions & opt,
                                     std::shared_ptr<Threads> share, std::string * err);

}  // namespace suzu::infer
