// 原生引擎：Suzu 两代模型的前向计算，实现 infer.h 的接口。
//
// 支持的结构是写死的：GPT-2，宽 768，头宽 64，FFN 3072，Q8_0 权重，输出层与词嵌入共用。
//  - UER 系列（PG200、PG100）：12 个头。
//  - Pleroma 系列：差分注意力，24 个 Q 头、12 个 KV 头，每个 KV 头的输出是 a1 - sigmoid(λ)·a2，λ 与 QKV 在同一个矩阵里。
// 别的结构加载时报错，不做通用推理。
//
// KV：每个字占一格，序列是一串格子的编号，复制序列只是复制编号、给格子的引用计数加一。注意力只读自己这条路径上的格子，
// 不扫整个缓存，也不需要掩码。
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "infer/infer.h"
#include "infer/native/gguf.h"
#include "infer/native/kernels.h"
#include "infer/native/pool.h"
#include "infer/native/prefix_cache.h"
#include "infer/r8_cache.h"

namespace suzu::nn {

namespace {

constexpr int kWidth = 768;
constexpr int kFfn = 3072;
constexpr int kKvHeads = 12;
constexpr int kLambdaRows = 32;                   // λ 补齐到 32 行
constexpr int kWidthBlocks = kWidth / kBlock;     // 24
constexpr int kFfnBlocks = kFfn / kBlock;         // 96
constexpr int kFfnSlices = 6;                     // GELU 与量化按 512 个数一片

// 按 64 字节对齐、只增不减的缓冲区。扩大时不保留内容
template<class T>
class Buffer {
public:
    Buffer() = default;
    ~Buffer() { release(); }
    Buffer(const Buffer &) = delete;
    Buffer & operator=(const Buffer &) = delete;
    T * reserve(size_t n) {
        if (n > size_) {
            release();
            p_ = static_cast<T *>(::operator new(n * sizeof(T), std::align_val_t(64)));
            size_ = n;
        }
        return p_;
    }
    T * get() const { return p_; }

private:
    void release() {
        if (p_) ::operator delete(p_, std::align_val_t(64));
        p_ = nullptr;
        size_ = 0;
    }
    T * p_ = nullptr;
    size_t size_ = 0;
};

// KV 存储：向系统要的零页，没写过的部分不占物理内存
class PageBuffer {
public:
    ~PageBuffer() {
        if (!p_) return;
#if defined(_WIN32)
        VirtualFree(p_, 0, MEM_RELEASE);
#else
        munmap(p_, bytes_);
#endif
    }
    bool allocate(size_t bytes) {
#if defined(_WIN32)
        p_ = VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
        void * p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        p_ = p == MAP_FAILED ? nullptr : p;
#endif
        bytes_ = bytes;
        return p_ != nullptr;
    }
    void * get() const { return p_; }

private:
    void * p_ = nullptr;
    size_t bytes_ = 0;
};

// 重排后的矩阵：groups 组，每组 kernels.lanes 个输出、blocks 块
struct Matrix {
    std::shared_ptr<void> data;
    int groups = 0;
    int blocks = 0;
    size_t group_bytes = 0;
    const void * group(int g) const { return static_cast<const char *>(data.get()) + (size_t)g * group_bytes; }
};

struct Layer {
    const float *norm1_w, *norm1_b, *norm2_w, *norm2_b;
    const float *qkv_b, *out_b, *up_b, *down_b;
    Matrix qkv, out, up, down;
};

}  // namespace

class NativeWeights final : public infer::Weights {
public:
    static std::shared_ptr<NativeWeights> load(const infer::LoadOptions & opt, std::string * err);
    const infer::Meta & meta() const override { return meta_; }

    const Kernels & k = best_kernels();
    infer::Meta meta_;
    bool diff = false;          // 差分注意力（Pleroma）
    int q_dim = 0;              // Q 的总宽：768 或 1536
    int qkv_rows = 0;
    int vocab_stride = 0;       // 输出层补齐到整组后的行数
    float eps = 0;
    const Q8Block * tok = nullptr;
    const float *pos = nullptr, *norm_w = nullptr, *norm_b = nullptr;
    Matrix head;
    std::vector<Layer> layers;

private:
    bool pack(const Gguf::Tensor & t, Matrix * m, std::string * err) const;
    std::unique_ptr<Gguf> file_;
};

bool NativeWeights::pack(const Gguf::Tensor & t, Matrix * m, std::string * err) const {
    m->blocks = (int)(t.cols / kBlock);
    m->groups = (int)((t.rows + k.lanes - 1) / k.lanes);
    m->group_bytes = (size_t)m->blocks * k.block_bytes;
    const size_t bytes = m->group_bytes * (size_t)m->groups;
    const size_t src_bytes = (size_t)m->groups * k.lanes * m->blocks * sizeof(Q8Block);
    // 行数不是整组时（UER 的 5142 个输出）补零行：补出来的输出不读
    const void * src = t.data;
    std::vector<unsigned char> padded;
    if (src_bytes != t.bytes) {
        padded.assign(src_bytes, 0);
        std::memcpy(padded.data(), t.data, t.bytes);
        src = padded.data();
    }
    auto fill = [&](void * dst) {
        const auto * s = static_cast<const Q8Block *>(src);
        std::vector<const Q8Block *> rows((size_t)k.lanes);
        for (int g = 0; g < m->groups; g++) {
            for (int i = 0; i < k.lanes; i++) rows[(size_t)i] = s + ((size_t)g * k.lanes + i) * m->blocks;
            k.pack(rows.data(), m->blocks, static_cast<char *>(dst) + (size_t)g * m->group_bytes);
        }
    };
    if (auto * cache = R8Cache::current) m->data = cache->get(src, src_bytes, t.cols + k.cache_tag, bytes, fill);
    if (!m->data) {   // 没有缓存目录，或写不进去：放在堆上
        void * p = ::operator new(bytes, std::align_val_t(64), std::nothrow);
        if (!p) {
            if (err) *err = "out of memory";
            return false;
        }
        m->data = std::shared_ptr<void>(p, [](void * q) { ::operator delete(q, std::align_val_t(64)); });
        fill(p);
    }
    R8Cache::release_source(t.data, t.bytes);
    return true;
}

std::shared_ptr<NativeWeights> NativeWeights::load(const infer::LoadOptions & opt, std::string * err) {
    auto fail = [&](const std::string & why) {
        if (err) *err = why;
        return nullptr;
    };
    struct Close { void operator()(FILE * f) const { std::fclose(f); } };
    std::unique_ptr<FILE, Close> own;
    FILE * f = opt.file;
    if (!f) {
        own.reset(std::fopen(opt.path.c_str(), "rb"));
        f = own.get();
    }
    if (!f) return fail("model unreadable: " + opt.path);
    auto w = std::make_shared<NativeWeights>();
    std::string why;
    w->file_ = Gguf::open(f, &why);
    if (!w->file_) return fail("model unreadable: " + opt.path + " (" + why + ")");
    const Gguf & g = *w->file_;

    auto & m = w->meta_;
    m.arch = g.str("general.architecture");
    m.name = g.str("general.name");
    if (m.arch != "gpt2") return fail("not a Suzu model (architecture " + m.arch + ")");
    m.n_layer = (int)g.integer("gpt2.block_count", 0);
    m.n_ctx_train = (int)g.integer("gpt2.context_length", 0);
    const int64_t heads = g.integer("gpt2.attention.head_count", 0);
    const int64_t kv_heads = g.integer("gpt2.attention.head_count_kv", heads);
    w->diff = heads == 2 * kKvHeads;
    w->eps = (float)g.real("gpt2.attention.layer_norm_epsilon", 1e-5);
    if (g.integer("gpt2.embedding_length", 0) != kWidth || g.integer("gpt2.feed_forward_length", 0) != kFfn ||
        kv_heads != kKvHeads || (heads != kKvHeads && !w->diff) ||
        g.integer("gpt2.attention.key_length", kHeadDim) != kHeadDim ||
        g.integer("gpt2.attention.value_length", kHeadDim) != kHeadDim ||
        m.n_layer < 1 || m.n_layer > 64 || m.n_ctx_train < 2 || m.n_ctx_train > 65536 || g.tensor("output.weight"))
        return fail("unsupported model shape: " + opt.path);
    w->q_dim = w->diff ? 2 * kWidth : kWidth;
    w->qkv_rows = w->q_dim + 2 * kWidth + (w->diff ? kLambdaRows : 0);

    std::string missing;
    auto need = [&](const std::string & name, int type, int64_t cols, int64_t rows) -> const Gguf::Tensor * {
        static const Gguf::Tensor none;
        const auto * t = g.tensor(name);
        if (t && t->type == type && t->cols == cols && (rows < 0 || t->rows == rows)) return t;
        if (missing.empty()) missing = name;
        return &none;
    };
    auto vec = [&](const std::string & name, int64_t n) {
        return static_cast<const float *>(need(name, Gguf::kF32, n, 1)->data);
    };
    const auto * tok = need("token_embd.weight", Gguf::kQ8, kWidth, -1);
    m.n_vocab = (int)tok->rows;
    w->tok = static_cast<const Q8Block *>(tok->data);
    w->pos = static_cast<const float *>(need("position_embd.weight", Gguf::kF32, kWidth, m.n_ctx_train)->data);
    w->norm_w = vec("output_norm.weight", kWidth);
    w->norm_b = vec("output_norm.bias", kWidth);
    struct Sources { const Gguf::Tensor *qkv, *out, *up, *down; };
    std::vector<Sources> src;
    for (int i = 0; i < m.n_layer; i++) {
        const std::string b = "blk." + std::to_string(i) + ".";
        Layer l{};
        l.norm1_w = vec(b + "attn_norm.weight", kWidth);
        l.norm1_b = vec(b + "attn_norm.bias", kWidth);
        l.norm2_w = vec(b + "ffn_norm.weight", kWidth);
        l.norm2_b = vec(b + "ffn_norm.bias", kWidth);
        l.qkv_b = vec(b + "attn_qkv.bias", w->qkv_rows);
        l.out_b = vec(b + "attn_output.bias", kWidth);
        l.up_b = vec(b + "ffn_up.bias", kFfn);
        l.down_b = vec(b + "ffn_down.bias", kWidth);
        src.push_back({need(b + "attn_qkv.weight", Gguf::kQ8, kWidth, w->qkv_rows),
                       need(b + "attn_output.weight", Gguf::kQ8, kWidth, kWidth),
                       need(b + "ffn_up.weight", Gguf::kQ8, kWidth, kFfn),
                       need(b + "ffn_down.weight", Gguf::kQ8, kFfn, kWidth)});
        w->layers.push_back(std::move(l));
    }
    if (!missing.empty()) return fail("unsupported model (tensor " + missing + "): " + opt.path);

    // 三端发布平台把重排结果放进只读文件映射；Linux 主机上只在指定了 SUZU_R8_CACHE_DIR 时用
#if defined(__APPLE__) || defined(__ANDROID__) || defined(_WIN32)
    const bool use_cache = true;
#else
    const bool use_cache = std::getenv("SUZU_R8_CACHE_DIR") != nullptr;
#endif
    R8Cache cache(use_cache, opt.path, true);
    if (!w->pack(*tok, &w->head, err)) return nullptr;
    w->vocab_stride = w->head.groups * w->k.lanes;
    for (size_t i = 0; i < src.size(); i++) {
        Layer & l = w->layers[i];
        if (!w->pack(*src[i].qkv, &l.qkv, err) || !w->pack(*src[i].out, &l.out, err) ||
            !w->pack(*src[i].up, &l.up, err) || !w->pack(*src[i].down, &l.down, err)) return nullptr;
    }
    return w;
}

class NativeSession final : public infer::Session, private Job {
public:
    NativeSession(std::shared_ptr<NativeWeights> w, const infer::SessionOptions & opt, std::shared_ptr<Pool> pool)
        : w_(std::move(w)), k_(w_->k), pool_(std::move(pool)), n_cells_(opt.n_ctx), max_batch_(opt.n_batch),
          seqs_((size_t)opt.seq_max), refs_((size_t)opt.n_ctx, 0),
          tokens_(opt.cache_prefixes ? (size_t)opt.n_ctx : 0) {}

    bool init(std::string * err) {
        if (n_cells_ < 1 || seqs_.empty() || max_batch_ < 1) {
            if (err) *err = "cannot create context";
            return false;
        }
        layer_kv_ = (size_t)n_cells_ * kWidth * 2;
        if (!kv_.allocate(layer_kv_ * w_->layers.size() * sizeof(half))) {
            if (err) *err = "cannot create context";
            return false;
        }
        return true;
    }

    int decode(const infer::Batch & batch, int n_threads) override;
    int decoded_rows(int before) const override {
        if (before < 0) return (int)pending_.size();
        return (int)(std::lower_bound(pending_.begin(), pending_.end(), before) - pending_.begin());
    }
    infer::Row row(int i) override {
        if (i < 0) i = last_output_;
        if (i < 0 || (size_t)i >= out_of_.size()) return {};
        if (const auto & hit = hits_[(size_t)i]) return {hit->logits.data(), hit->peak, hit->lse};
        if (out_of_[(size_t)i] < 0) return {};
        const int r = out_of_[(size_t)i];
        return {logits_.get() + (size_t)r * w_->vocab_stride, peaks_[(size_t)r], lses_[(size_t)r]};
    }

    void clear_prefix_cache() override {
        for (int c; (c = cache_.evict()) >= 0;) release_cell(c);
    }
    void clear() override {
        cache_.clear();
        hits_.clear();
        out_of_.clear();
        for (auto & s : seqs_) s.clear();
        std::fill(refs_.begin(), refs_.end(), (uint16_t)0);
        lowest_free_ = 0;
    }
    void seq_rm(int seq, int from) override {
        auto & s = seqs_[(size_t)seq];
        while ((int)s.size() > std::max(0, from)) pop(s);
    }
    void seq_cp(int src, int dst, int n) override {
        if (src == dst) return;
        seq_rm(dst, 0);
        const auto & s = seqs_[(size_t)src];
        const size_t count = n < 0 ? s.size() : std::min(s.size(), (size_t)n);
        auto & d = seqs_[(size_t)dst];
        d.assign(s.begin(), s.begin() + (long)count);
        for (int32_t c : d) refs_[(size_t)c]++;
    }
    void set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats) override {
        flag_ = flag;
        beats_ = beats;
    }
    std::shared_ptr<infer::Threads> threads() const override { return pool_; }

private:
    enum class Op : uint8_t { Embed, AttnIn, Qkv, StoreKv, Attend, Out, FfnIn, Up, Gelu, Down, HeadIn, Head, Normalize };
    struct Phase { Op op; int layer; int units; int step; };   // units 个单位，每块 step 个

    void pop(std::vector<int32_t> & s) {
        const int32_t c = s.back();
        s.pop_back();
        release_cell(c);
    }
    void remember();
    void release_cell(int c) {
        if (--refs_[(size_t)c] == 0) lowest_free_ = std::min(lowest_free_, (int)c);
    }
    bool place(const infer::Batch & batch);
    void plan(int n_threads);
    void add_phase(Op op, int layer, int units, int step) {
        phases_.push_back({op, layer, units, step});
        chunks_.push_back((uint32_t)((units + step - 1) / step));
    }
    bool enter(uint32_t) override {
        if (beats_) beats_->fetch_add(1, std::memory_order_relaxed);
        return !(flag_ && flag_->load(std::memory_order_relaxed));
    }
    void run_chunk(uint32_t phase, uint32_t chunk) override;
    void matmul(const Matrix & m, int g0, int g1, int rows, const uint8_t * q, const float * d, const float * bias,
                float * out, int stride) const;
    void norm_and_quantize(const float * x, const float * w, const float * b, int row) const {
        alignas(64) float t[kWidth];
        k_.norm(x, w, b, w_->eps, kWidth, t);
        k_.quantize(t, kWidthBlocks, q_.get() + (size_t)row * kWidth, d_.get() + (size_t)row * kWidthBlocks);
    }
    half * kv_at(int layer, bool value, int head) const {
        return static_cast<half *>(kv_.get()) + layer_kv_ * (size_t)layer +
               ((size_t)(value ? kKvHeads : 0) + (size_t)head) * (size_t)n_cells_ * kHeadDim;
    }

    std::shared_ptr<NativeWeights> w_;
    const Kernels & k_;
    std::shared_ptr<Pool> pool_;
    const int n_cells_;
    const int max_batch_;

    PageBuffer kv_;                              // [层][K、V][头][格][64]
    size_t layer_kv_ = 0;
    std::vector<std::vector<int32_t>> seqs_;     // 序列 → 各位置的格子
    std::vector<uint16_t> refs_;                 // 格子被几条序列引用
    TokenSeq tokens_, key_;
    PrefixCache cache_;
    std::vector<PrefixCache::Hit> hits_;
    std::vector<int> pending_;                   // 实际计算的行 → 调用者的批次下标
    int last_output_ = -1;
    int lowest_free_ = 0;                        // 比它小的格子都在用：格子总是从低处取，碰过的内存页最少

    // 一次解码的状态
    int n_ = 0;                                  // 字数
    const infer::Batch * batch_ = nullptr;
    std::vector<int32_t> cell_, path_, path_begin_;   // 第 i 个字的格子；它能看到的格子（按位置，含自己）
    std::vector<int> out_rows_, out_of_, placed_;
    std::vector<Phase> phases_;
    Buffer<float> x_, xo_, qkv_, y_, up_, logits_, d_, fd_;   // xo_：最后一层起只剩要输出的行
    Buffer<uint8_t> q_, fq_;
    std::vector<float> peaks_;
    std::vector<double> lses_;

    const std::atomic<bool> * flag_ = nullptr;
    std::atomic<uint64_t> * beats_ = nullptr;
};

// 给每个字分配格子，记下它的路径。失败时撤销已分配的
bool NativeSession::place(const infer::Batch & batch) {
    cell_.clear(); path_.clear(); path_begin_.assign(1, 0); out_rows_.clear(); placed_.clear();
    out_of_.assign(batch.items.size(), -1);
    pending_.clear();
    hits_.assign(batch.items.size(), {});
    last_output_ = -1;
    bool ok = true;
    for (size_t i = 0; i < batch.items.size() && ok; i++) {
        const auto & it = batch.items[i];
        ok = it.n_seq > 0 && it.seq_begin >= 0 && (size_t)it.seq_begin + it.n_seq <= batch.seqs.size() &&
             it.token >= 0 && it.token < w_->meta_.n_vocab && it.pos >= 0 && it.pos < w_->meta_.n_ctx_train;
        for (int s = 0; s < it.n_seq && ok; s++) {
            const int seq = batch.seqs[(size_t)(it.seq_begin + s)];
            ok = seq >= 0 && (size_t)seq < seqs_.size() && (int)seqs_[(size_t)seq].size() == it.pos;   // 位置必须接着上一个字
        }
        if (!ok) break;
        const auto & path = seqs_[(size_t)batch.seqs[(size_t)it.seq_begin]];
        if (it.logits) last_output_ = (int)i;
        if (!tokens_.empty()) {
            // 共写的格子只能有一种历史，否则后续用第二条序列查缓存时会拿到第一条的 KV。
            for (int s = 1; s < it.n_seq && ok; s++) {
                const auto & other = seqs_[(size_t)batch.seqs[(size_t)(it.seq_begin + s)]];
                ok = std::equal(path.begin(), path.end(), other.begin(),
                                [&](int a, int b) { return tokens_[(size_t)a] == tokens_[(size_t)b]; });
            }
            if (!ok) break;
            key_.clear();
            for (int c : path) key_.push_back(tokens_[(size_t)c]);
            key_.push_back(it.token);
            hits_[i] = cache_.find(key_);
        }
        int c = hits_[i] ? hits_[i]->cell : -1;
        if (c < 0) {
            // 缓存不能挤占正在解码的容量。格子不足时先释放缓存的引用。
            while (lowest_free_ < n_cells_ && refs_[(size_t)lowest_free_]) lowest_free_++;
            while (lowest_free_ == n_cells_) {
                const int old = cache_.evict();
                if (old < 0) { ok = false; break; }
                release_cell(old);
            }
            if (!ok) break;
            c = lowest_free_++;
            if (!tokens_.empty()) tokens_[(size_t)c] = it.token;
        }
        for (int s = 0; s < it.n_seq; s++) {
            const int seq = batch.seqs[(size_t)(it.seq_begin + s)];
            seqs_[(size_t)seq].push_back(c);
            refs_[(size_t)c]++;
            placed_.push_back(seq);
        }
        if (hits_[i]) {
            if (!it.logits) hits_[i].reset();
            continue;
        }
        pending_.push_back((int)i);
        cell_.push_back(c);
        path_.insert(path_.end(), path.begin(), path.end());
        path_begin_.push_back((int32_t)path_.size());
        if (it.logits) { out_of_[i] = (int)out_rows_.size(); out_rows_.push_back((int)pending_.size() - 1); }
    }
    if (!ok) for (; !placed_.empty(); placed_.pop_back()) pop(seqs_[(size_t)placed_.back()]);
    return ok;
}

void NativeSession::remember() {
    if (tokens_.empty()) return;
    for (int i : out_rows_) {
        key_.clear();
        for (int j = path_begin_[i]; j < path_begin_[i + 1]; j++)
            key_.push_back(tokens_[(size_t)path_[j]]);
        const int c = cell_[i];
        if (cache_.insert(key_, c, row(pending_[i]), w_->meta_.n_vocab)) {
            refs_[(size_t)c]++;
            if (cache_.over_limit()) release_cell(cache_.evict());
        }
    }
}

void NativeSession::plan(int n_threads) {
    phases_.clear();
    chunks_.clear();
    const int n_out = (int)out_rows_.size(), last = (int)w_->layers.size() - 1;
    // 矩阵乘按组切块。块数取线程数的 3 倍：有线程掉队时别的线程能多做几块
    auto mat = [&](Op op, int layer, const Matrix & m) {
        const int parts = n_threads > 1 ? n_threads * 3 : 1;
        add_phase(op, layer, m.groups, std::max(1, (m.groups + parts - 1) / parts));
    };
    // 逐行、逐头的小活：每块不少于 grain 个单位
    auto rows = [&](Op op, int layer, int units, int grain) {
        add_phase(op, layer, units, std::max(grain, n_threads > 1 ? units / (n_threads * 3) : units));
    };
    rows(Op::Embed, 0, n_, 1);
    for (int l = 0; l <= last; l++) {
        const Layer & L = w_->layers[(size_t)l];
        if (l > 0) rows(Op::AttnIn, l, n_, 1);   // 上一层的残差 + 归一化 + 量化
        mat(Op::Qkv, l, L.qkv);
        rows(Op::StoreKv, l, n_, 4);
        const int m = l == last ? n_out : n_;   // 最后一层只有要输出的行往下算
        if (m == 0) return;
        rows(Op::Attend, l, m * kKvHeads, 3);
        mat(Op::Out, l, L.out);
        rows(Op::FfnIn, l, m, 1);
        mat(Op::Up, l, L.up);
        rows(Op::Gelu, l, m * kFfnSlices, 1);
        mat(Op::Down, l, L.down);
    }
    rows(Op::HeadIn, 0, n_out, 1);
    mat(Op::Head, 0, w_->head);
    rows(Op::Normalize, 0, n_out, 1);
}

void NativeSession::matmul(const Matrix & m, int g0, int g1, int rows, const uint8_t * q, const float * d,
                           const float * bias, float * out, int stride) const {
    for (int g = g0; g < g1; g++)
        for (int r = 0; r < rows; r += kMaxTile)
            k_.matmul(m.group(g), m.blocks, q + (size_t)r * m.blocks * kBlock, d + (size_t)r * m.blocks,
                      std::min(kMaxTile, rows - r), bias ? bias + g * k_.lanes : nullptr,
                      out + (size_t)r * stride + g * k_.lanes, stride);
}

void NativeSession::run_chunk(uint32_t phase, uint32_t chunk) {
    const Phase & ph = phases_[phase];
    const int a = (int)chunk * ph.step, b = std::min(a + ph.step, ph.units);
    const Layer & L = w_->layers[(size_t)ph.layer];
    const bool last = ph.layer + 1 == (int)w_->layers.size();
    const int n_out = (int)out_rows_.size();
    const int m = last ? n_out : n_;                  // 注意力之后还要算的行数
    const int qkv_stride = w_->qkv_rows;
    switch (ph.op) {
        case Op::Embed:
            for (int i = a; i < b; i++) {
                float * x = x_.get() + (size_t)i * kWidth;
                const auto & it = batch_->items[(size_t)pending_[i]];
                k_.embed(w_->tok + (size_t)it.token * kWidthBlocks, w_->pos + (size_t)it.pos * kWidth, kWidth, x);
                norm_and_quantize(x, L.norm1_w, L.norm1_b, i);
            }
            break;
        case Op::AttnIn:
            for (int i = a; i < b; i++) {
                float * x = x_.get() + (size_t)i * kWidth;
                k_.add(x, y_.get() + (size_t)i * kWidth, kWidth);
                norm_and_quantize(x, L.norm1_w, L.norm1_b, i);
            }
            break;
        case Op::Qkv:
            matmul(L.qkv, a, b, n_, q_.get(), d_.get(), L.qkv_b, qkv_.get(), qkv_stride);
            break;
        case Op::StoreKv:
            for (int i = a; i < b; i++) {
                const float * k = qkv_.get() + (size_t)i * qkv_stride + w_->q_dim;
                const size_t at = (size_t)cell_[(size_t)i] * kHeadDim;
                for (int h = 0; h < kKvHeads; h++) {
                    k_.to_half(k + h * kHeadDim, kHeadDim, kv_at(ph.layer, false, h) + at);
                    k_.to_half(k + kWidth + h * kHeadDim, kHeadDim, kv_at(ph.layer, true, h) + at);
                }
            }
            break;
        case Op::Attend: {
            alignas(64) float t1[kHeadDim], t2[kHeadDim];
            thread_local std::vector<float> scratch;
            for (int u = a; u < b; u++) {
                const int r = u / kKvHeads, h = u % kKvHeads;
                const int i = last ? out_rows_[(size_t)r] : r;
                const int32_t * cells = path_.data() + path_begin_[(size_t)i];
                const int len = path_begin_[(size_t)i + 1] - path_begin_[(size_t)i];
                if (scratch.size() < (size_t)len + 8) scratch.resize((size_t)len + 64);
                const float * row = qkv_.get() + (size_t)i * qkv_stride;
                const half * k = kv_at(ph.layer, false, h);
                const half * v = kv_at(ph.layer, true, h);
                if (w_->diff) {
                    k_.attend(row + 2 * h * kHeadDim, k, v, cells, len, scratch.data(), t1);
                    k_.attend(row + (2 * h + 1) * kHeadDim, k, v, cells, len, scratch.data(), t2);
                    k_.diff(t1, t2, row[w_->q_dim + 2 * kWidth + h], t1);
                } else {
                    k_.attend(row + h * kHeadDim, k, v, cells, len, scratch.data(), t1);
                }
                constexpr int hb = kHeadDim / kBlock;   // 头宽正好两块，各头可以各自量化
                k_.quantize(t1, hb, q_.get() + (size_t)r * kWidth + h * kHeadDim, d_.get() + (size_t)r * kWidthBlocks + h * hb);
            }
            break;
        }
        case Op::Out:
            matmul(L.out, a, b, m, q_.get(), d_.get(), L.out_b, y_.get(), kWidth);
            break;
        case Op::FfnIn:
            for (int r = a; r < b; r++) {
                float * x = x_.get() + (size_t)r * kWidth;
                if (last) {
                    float * o = xo_.get() + (size_t)r * kWidth;
                    std::memcpy(o, x_.get() + (size_t)out_rows_[(size_t)r] * kWidth, kWidth * sizeof(float));
                    x = o;
                }
                k_.add(x, y_.get() + (size_t)r * kWidth, kWidth);
                norm_and_quantize(x, L.norm2_w, L.norm2_b, r);
            }
            break;
        case Op::Up:
            matmul(L.up, a, b, m, q_.get(), d_.get(), L.up_b, up_.get(), kFfn);
            break;
        case Op::Gelu: {
            constexpr int len = kFfn / kFfnSlices;
            for (int u = a; u < b; u++) {
                float * x = up_.get() + (size_t)u * len;
                k_.gelu(x, len);
                k_.quantize(x, len / kBlock, fq_.get() + (size_t)u * len, fd_.get() + (size_t)u * (len / kBlock));
            }
            break;
        }
        case Op::Down:
            matmul(L.down, a, b, m, fq_.get(), fd_.get(), L.down_b, y_.get(), kWidth);
            break;
        case Op::HeadIn:
            for (int r = a; r < b; r++) {
                float * x = xo_.get() + (size_t)r * kWidth;
                k_.add(x, y_.get() + (size_t)r * kWidth, kWidth);
                norm_and_quantize(x, w_->norm_w, w_->norm_b, r);
            }
            break;
        case Op::Head:
            matmul(w_->head, a, b, n_out, q_.get(), d_.get(), nullptr, logits_.get(), w_->vocab_stride);
            break;
        case Op::Normalize:
            for (int r = a; r < b; r++)
                k_.normalizer(logits_.get() + (size_t)r * w_->vocab_stride, w_->meta_.n_vocab, &peaks_[(size_t)r], &lses_[(size_t)r]);
            break;
    }
}

int NativeSession::decode(const infer::Batch & batch, int n_threads) {
    if (batch.items.empty() || batch.size() > max_batch_) return -1;
    batch_ = &batch;
    if (!place(batch)) { out_of_.clear(); out_rows_.clear(); return 1; }
    n_ = (int)pending_.size();
    const size_t n = (size_t)n_, n_out = out_rows_.size();
    x_.reserve(n * kWidth);
    xo_.reserve(n_out * kWidth);
    y_.reserve(n * kWidth);
    qkv_.reserve(n * (size_t)w_->qkv_rows);
    up_.reserve(n * kFfn);
    q_.reserve(n * kWidth);
    d_.reserve(n * kWidthBlocks);
    fq_.reserve(n * kFfn);
    fd_.reserve(n * kFfnBlocks);
    logits_.reserve(n_out * (size_t)w_->vocab_stride);
    peaks_.resize(n_out);
    lses_.resize(n_out);
    if (n_) plan(n_threads);
    start();
    bool ok = enter(0);
    if (ok && n_) {
        pool_->run(*this, n_threads);
        ok = !aborted();
    }
    if (ok) { remember(); return 0; }
    for (; !placed_.empty(); placed_.pop_back()) pop(seqs_[(size_t)placed_.back()]);
    out_of_.clear();
    out_rows_.clear();
    return 2;
}

}  // namespace suzu::nn

namespace suzu::infer {

std::shared_ptr<Weights> load_weights(const LoadOptions & opt, std::string * err) {
    return nn::NativeWeights::load(opt, err);
}

std::unique_ptr<Session> new_session(std::shared_ptr<Weights> weights, const SessionOptions & opt,
                                     std::shared_ptr<Threads> share, std::string * err) {
    auto w = std::static_pointer_cast<nn::NativeWeights>(weights);
    auto pool = std::static_pointer_cast<nn::Pool>(share);
    if (!pool) pool = std::make_shared<nn::Pool>(std::max(1, opt.n_threads), opt.poll);
    auto s = std::make_unique<nn::NativeSession>(std::move(w), opt, std::move(pool));
    if (!s->init(err)) return nullptr;
    return s;
}

}  // namespace suzu::infer
