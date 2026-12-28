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
#include <chrono>
#include <thread>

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

#include "infer/cells.h"
#include "infer/infer.h"
#include "infer/native/gguf.h"
#include "infer/native/kernels.h"
#include "infer/native/model.h"
#include "infer/native/pool.h"
#include "infer/r8_cache.h"
#ifdef SUZU_VULKAN
#include "infer/vulkan/vulkan.h"
#endif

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

struct Layer : LayerSource {
    Matrix qkv, out, up, down;
};

}  // namespace

class NativeWeights final : public infer::Weights, public ModelSource {
public:
    static std::shared_ptr<NativeWeights> load(const infer::LoadOptions & opt, std::string * err);
    const infer::Meta & meta() const override { return meta_; }

    const Kernels & k = best_kernels();
    infer::Meta meta_;
    int vocab_stride = 0;       // 输出层补齐到整组后的行数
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
        const auto q8 = [](const Gguf::Tensor * t) { return static_cast<const Q8Block *>(t->data); };
        l.qkv_w = q8(src.back().qkv);
        l.out_w = q8(src.back().out);
        l.up_w = q8(src.back().up);
        l.down_w = q8(src.back().down);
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

#ifdef SUZU_VULKAN
double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
#endif

class NativeSession final : public infer::Session, private Job {
public:
    NativeSession(std::shared_ptr<NativeWeights> w, const infer::SessionOptions & opt, std::shared_ptr<Pool> pool)
        : w_(std::move(w)), k_(w_->k), pool_(std::move(pool)), n_cells_(opt.n_ctx), max_batch_(opt.n_batch),
          cells_(opt.seq_max, opt.n_ctx, opt.cache_prefixes) {}

    bool init(std::string * err) {
        if (!cells_.valid() || max_batch_ < 1) {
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
#ifdef SUZU_VULKAN
    ~NativeSession() override {
        gpu_cancel_ = true;
        if (gpu_thread_.joinable()) gpu_thread_.join();
        for (auto * d : {&gpu_, &gpu_ready_, &gpu_parked_, &gpu_dead_}) release_in_background(std::move(*d), w_);
    }
    enum class GpuTest { None, Force, Swap, Fail };    // 测试用：不比速度；Swap 每 3 次解码换一次设备，Fail 在第 3 次解码时当作显卡出错
    // index 小于 0：先用 CPU，后台准备显卡，实测更快才切换；之后显卡变慢就回到 CPU，过会儿再试。
    // 否则现在就用这块显卡（测试）
    bool start_gpu(const infer::SessionOptions & opt, int index, std::string * err, GpuTest test = GpuTest::None);
    std::string gpu_note() const override { return gpu_note_; }
#endif

    int decode(const infer::Batch & batch, int n_threads) override;
    int decoded_rows(int before) const override {
        const auto & rows = place_.rows;
        return before < 0 ? (int)rows.size() : (int)(std::lower_bound(rows.begin(), rows.end(), before) - rows.begin());
    }
    infer::Row row(int i) override {
        if (i < 0) i = place_.last_output;
        if (i < 0 || (size_t)i >= place_.out_of.size()) return {};
        if (const auto & hit = place_.hits[(size_t)i]) return {hit->logits.data(), hit->peak, hit->lse};
        const int r = place_.out_of[(size_t)i];
        return r < 0 ? infer::Row{} : output((size_t)r);
    }

    void clear() override { cells_.clear(); }
    void clear_prefix_cache() override { cells_.clear_cache(); }
    void seq_rm(int seq, int from) override { cells_.rm(seq, from); }
    void seq_cp(int src, int dst, int n) override { cells_.cp(src, dst, n); }
    void set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats) override {
        flag_ = flag;
        beats_ = beats;
    }
    std::shared_ptr<infer::Threads> threads() const override { return pool_; }

private:
    enum class Op : uint8_t { Embed, AttnIn, Qkv, StoreKv, Attend, Out, FfnIn, Up, Gelu, Down, HeadIn, Head, Normalize };
    struct Phase { Op op; int layer; int units; int step; };   // units 个单位，每块 step 个

    infer::Row output(size_t r) const { return {out_ + r * out_stride_, peaks_[r], lses_[r]}; }
    int finish() {
        cells_.remember(place_, w_->meta_.n_vocab, [this](size_t r) { return output(r); });
        return 0;
    }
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
    Cells cells_;
    const float * out_ = nullptr;                // 这次解码的输出，每行 out_stride_ 个
    size_t out_stride_ = 0;
#ifdef SUZU_VULKAN
    static constexpr int kProbeSmall = 8, kProbeLarge = 64, kProbeCells = 128;
    static constexpr int kWatch = 12;
    static constexpr double kGpuGain = 0.9, kGpuReturn = 0.7, kGpuSlow = 1.0;      // 显卡与 CPU 用时之比：首次启用、停用后重新启用、停用
    static constexpr double kRetryMinMs = 10'000, kRetryMaxMs = 60'000;
    double probe_gpu(VulkanDecoder & gpu) const;
    bool probe_cpu(const infer::SessionOptions & opt);
    bool choose_device();
    void retry_gpu();
    void enter_gpu(std::unique_ptr<VulkanDecoder> gpu);
    void park_gpu(std::unique_ptr<VulkanDecoder> gpu);
    void lose_gpu();
    void watch_gpu(double ms);
    std::unique_ptr<VulkanDecoder> gpu_;         // 非空时在显卡上算，CPU 的 KV 不再更新
    std::unique_ptr<VulkanDecoder> gpu_dead_;    // 出过错的，不再用
    std::unique_ptr<VulkanDecoder> gpu_ready_;   // 后台线程准备好的，gpu_done_ 之后才能碰
    std::unique_ptr<VulkanDecoder> gpu_parked_;  // 太慢而停用的，重测时归后台线程
    std::string gpu_ready_note_, gpu_note_;
    GpuTest gpu_test_ = GpuTest::None;
    int swap_count_ = 0, fail_count_ = 0;
    double cpu_small_ms_ = 0, cpu_large_ms_ = 0;
    bool gpu_slow_ = false;
    int watched_ = 0;
    double gpu_ms_ = 0, cpu_ms_ = 0;             // 最近 watched_ 次解码：显卡实际用时、CPU 的估计
    double gpu_since_ms_ = 0, retry_at_ms_ = 0, retry_wait_ms_ = kRetryMinMs;
    std::atomic<bool> gpu_done_{false}, gpu_cancel_{false};
    std::thread gpu_thread_;
#endif

    // 一次解码的状态
    int n_ = 0;                                  // 要算的行数
    const infer::Batch * batch_ = nullptr;
    Placement place_;
    std::vector<Phase> phases_;
    Buffer<float> x_, xo_, qkv_, y_, up_, logits_, d_, fd_;   // xo_：最后一层起只剩要输出的行
    Buffer<uint8_t> q_, fq_;
    std::vector<float> peaks_;
    std::vector<double> lses_;

    const std::atomic<bool> * flag_ = nullptr;
    std::atomic<uint64_t> * beats_ = nullptr;
};

void NativeSession::plan(int n_threads) {
    phases_.clear();
    chunks_.clear();
    const int n_out = (int)place_.out_rows.size(), last = (int)w_->layers.size() - 1;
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
    const int n_out = (int)place_.out_rows.size();
    const int m = last ? n_out : n_;                  // 注意力之后还要算的行数
    const int qkv_stride = w_->qkv_rows;
    switch (ph.op) {
        case Op::Embed:
            for (int i = a; i < b; i++) {
                float * x = x_.get() + (size_t)i * kWidth;
                const auto & it = batch_->items[(size_t)place_.rows[(size_t)i]];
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
                const size_t at = (size_t)place_.cell[(size_t)i] * kHeadDim;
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
                const int i = last ? place_.out_rows[(size_t)r] : r;
                const int32_t * cells = place_.path.data() + place_.path_begin[(size_t)i];
                const int len = place_.path_begin[(size_t)i + 1] - place_.path_begin[(size_t)i];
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
                    std::memcpy(o, x_.get() + (size_t)place_.out_rows[(size_t)r] * kWidth, kWidth * sizeof(float));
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
#ifdef SUZU_VULKAN
    if (!choose_device()) return 2;
#endif
    if (!cells_.place(batch, w_->meta_, &place_)) return 1;
    n_ = place_.size();
    const size_t n = (size_t)n_, n_out = place_.out_rows.size();
    peaks_.resize(n_out);
    lses_.resize(n_out);
#ifdef SUZU_VULKAN
    if (gpu_) {
        if (!enter(0)) { cells_.undo(&place_); return 2; }
        if (!n_) return 0;                       // 全部命中缓存
        const double t0 = now_ms();
        const bool fail = gpu_test_ == GpuTest::Fail && ++fail_count_ == 3;
        if (fail || !gpu_->compute(batch, place_, beats_)) {
            cells_.undo(&place_);
            lose_gpu();
            return 2;
        }
        watch_gpu(now_ms() - t0);
        out_ = gpu_->logits();
        out_stride_ = (size_t)gpu_->stride();
        for (size_t r = 0; r < n_out; r++) k_.normalizer(out_ + r * out_stride_, w_->meta_.n_vocab, &peaks_[r], &lses_[r]);
        return finish();
    }
#endif
    x_.reserve(n * kWidth);
    xo_.reserve(n_out * kWidth);
    y_.reserve(n * kWidth);
    qkv_.reserve(n * (size_t)w_->qkv_rows);
    up_.reserve(n * kFfn);
    q_.reserve(n * kWidth);
    d_.reserve(n * kWidthBlocks);
    fq_.reserve(n * kFfn);
    fd_.reserve(n * kFfnBlocks);
    out_stride_ = (size_t)w_->vocab_stride;
    out_ = logits_.reserve(n_out * out_stride_);
    if (n_) plan(n_threads);
    start();
    bool ok = enter(0);
    if (ok && n_) {
        pool_->run(*this, n_threads);
        ok = !aborted();
    }
    if (ok) return finish();
    cells_.undo(&place_);
    return 2;
}

#ifdef SUZU_VULKAN
namespace {

// 一次典型解码（24 字上文后接 cands 个候选字）的耗时中位数。失败返回负数
template<class Decode>
double typical_ms(const infer::Meta & meta, const std::atomic<bool> & cancel, int cands, int runs, Decode decode) {
    constexpr int kContext = 24;
    const int skip = runs / 2;
    Cells cells(cands + 1, kContext + cands);
    Placement place;
    infer::Batch ctx, next;
    for (int i = 0; i < kContext; i++) ctx.add(1 + i % 64, i, 0, i + 1 == kContext);
    for (int i = 0; i < cands; i++) next.add(1 + i, kContext, 1 + i, true);
    if (meta.n_ctx_train <= kContext || meta.n_vocab <= 65 || !cells.place(ctx, meta, &place) || !decode(ctx, place)) return -1;
    std::vector<double> ms;
    for (int t = 0; t < skip + runs; t++) {
        if (cancel) return -1;
        for (int i = 0; i < cands; i++) cells.cp(0, 1 + i, -1);
        const double t0 = now_ms();
        if (!cells.place(next, meta, &place) || !decode(next, place)) return -1;
        if (t >= skip) ms.push_back(now_ms() - t0);
    }
    std::nth_element(ms.begin(), ms.begin() + runs / 2, ms.end());
    return ms[(size_t)runs / 2];
}

std::string gpu_text(const char * state, const VulkanDecoder & gpu, double g, double c) {
    char ms[64];
    std::snprintf(ms, sizeof ms, " (gpu %.2f ms, cpu %.2f ms)", g, c);
    return state + gpu.device() + ms;
}

}  // namespace

double NativeSession::probe_gpu(VulkanDecoder & gpu) const {
    if (n_cells_ < kProbeCells || max_batch_ < kProbeCells) return -1;
    return typical_ms(w_->meta_, gpu_cancel_, kProbeSmall, 15, [&](const infer::Batch & b, const Placement & p) { return gpu.compute(b, p, nullptr); });
}

// 空闲时 CPU 上两种批大小各要多久，其余按直线估
bool NativeSession::probe_cpu(const infer::SessionOptions & opt) {
    infer::SessionOptions o;
    o.seq_max = kProbeLarge + 1; o.n_ctx = kProbeCells; o.n_batch = kProbeLarge; o.n_threads = opt.n_threads;
    NativeSession cpu(w_, o, std::make_shared<Pool>(std::max(1, opt.n_threads), opt.poll));
    if (!cpu.init(nullptr)) return false;
    const auto run = [&](int cands, int runs) {
        cpu.clear();
        return typical_ms(w_->meta_, gpu_cancel_, cands, runs, [&](const infer::Batch & b, const Placement &) {
            if (b.items[0].pos) for (int i = 1; i <= cands; i++) cpu.seq_cp(0, i, -1);
            return cpu.decode(b, opt.n_threads) == 0;
        });
    };
    cpu_small_ms_ = run(kProbeSmall, 15);
    cpu_large_ms_ = run(kProbeLarge, 5);
    return cpu_small_ms_ > 0 && cpu_large_ms_ > 0;
}

bool NativeSession::start_gpu(const infer::SessionOptions & opt, int index, std::string * err, GpuTest test) {
    VulkanModel m{&w_->meta_, w_.get(), {}};
    for (const auto & l : w_->layers) m.layers.push_back(&l);
    gpu_test_ = test;
    if (index >= 0) {
        gpu_ = new_vulkan_decoder(m, n_cells_, max_batch_, index, err);
        if (gpu_) gpu_note_ = "on: " + gpu_->device();
        return gpu_ != nullptr;
    }
    gpu_note_ = "preparing";
    gpu_thread_ = std::thread([this, m, opt] {
        std::string why;
        auto gpu = new_vulkan_decoder(m, n_cells_, max_batch_, -1, &why);
        if (!gpu) {
            gpu_ready_note_ = "off: " + why;
        } else if (gpu_test_ != GpuTest::None) {
            gpu_ready_note_ = "on: " + gpu->device();
            gpu_ready_ = std::move(gpu);
        } else {
            const double g = probe_gpu(*gpu);
            if (g <= 0 || !probe_cpu(opt)) {
                gpu_ready_note_ = "off: decode failed, " + gpu->device();
            } else if (g < cpu_small_ms_ * kGpuGain) {
                gpu_ready_note_ = gpu_text("on: ", *gpu, g, cpu_small_ms_);
                gpu_ready_ = std::move(gpu);
            } else {
                gpu_ready_note_ = gpu_text("off: slower than cpu, ", *gpu, g, cpu_small_ms_);
                if (gpu->discrete()) gpu_parked_ = std::move(gpu);   // 独显可能只是正忙，过会儿再试；核显就是慢，不留
            }
        }
        if (gpu) release_in_background(std::move(gpu), w_);
        gpu_done_.store(true, std::memory_order_release);
    });
    return true;
}

// 停用着的显卡再测一次，够快就准备切回去
void NativeSession::retry_gpu() {
    gpu_thread_ = std::thread([this] {
        const double g = probe_gpu(*gpu_parked_);
        if (g <= 0) {
            gpu_ready_note_ = "off: " + gpu_parked_->device() + " failed";
            release_in_background(std::move(gpu_parked_), w_);
        } else if (g < cpu_small_ms_ * kGpuReturn) {
            gpu_ready_note_ = gpu_text("on: ", *gpu_parked_, g, cpu_small_ms_);
            gpu_ready_ = std::move(gpu_parked_);
        }
        gpu_done_.store(true, std::memory_order_release);
    });
}

// 每次解码之前：接手后台的结果，决定这次在哪边算。返回 false 时显存里的 KV 丢了，序列已清空
bool NativeSession::choose_device() {
    if (gpu_done_.load(std::memory_order_acquire)) {
        gpu_done_ = false;
        gpu_thread_.join();
        if (!gpu_ready_note_.empty()) gpu_note_ = std::move(gpu_ready_note_);
        gpu_ready_note_.clear();
        if (gpu_ready_) enter_gpu(std::move(gpu_ready_));
        else if (gpu_parked_) park_gpu(std::move(gpu_parked_));
    }
    if (gpu_test_ == GpuTest::Swap && ++swap_count_ % 3 == 0) {
        if (!gpu_) { enter_gpu(std::move(gpu_parked_)); return gpu_ != nullptr; }
        gpu_slow_ = true;
    }
    if (gpu_ && gpu_slow_) {
        if (!gpu_->save_kv(static_cast<half *>(kv_.get()), cells_.high())) { lose_gpu(); return false; }
        if (now_ms() - gpu_since_ms_ > kRetryMaxMs) retry_wait_ms_ = kRetryMinMs;   // 稳定用过一阵，重新从短间隔试起
        gpu_note_ = gpu_text("paused: busy, ", *gpu_, gpu_ms_ / kWatch, cpu_ms_ / kWatch);
        park_gpu(std::move(gpu_));
    }
    if (gpu_parked_ && !gpu_thread_.joinable() && gpu_test_ == GpuTest::None && now_ms() >= retry_at_ms_) retry_gpu();
    return true;
}

void NativeSession::enter_gpu(std::unique_ptr<VulkanDecoder> gpu) {
    if (!gpu->load_kv(static_cast<const half *>(kv_.get()), cells_.high())) {
        gpu_note_ = "off: cannot copy kv";
        gpu_dead_ = std::move(gpu);
        return;
    }
    gpu_ = std::move(gpu);
    gpu_since_ms_ = now_ms();
    gpu_slow_ = false;
    watched_ = 0;
    gpu_ms_ = cpu_ms_ = 0;
}

void NativeSession::park_gpu(std::unique_ptr<VulkanDecoder> gpu) {
    gpu_parked_ = std::move(gpu);
    retry_at_ms_ = now_ms() + retry_wait_ms_;
    retry_wait_ms_ = std::min(retry_wait_ms_ * 2, kRetryMaxMs);
}

// 显卡出错：KV 在显存里，跟着丢了。清空序列，上层下一次解码会失败并重建，之后在 CPU 上算
void NativeSession::lose_gpu() {
    gpu_note_ = "off: " + gpu_->device() + " failed";
    gpu_dead_ = std::move(gpu_);                 // 释放要几百毫秒，留到会话销毁
    cells_.clear();
}

// 每 kWatch 次解码结一次账：显卡用时超过 CPU 的估计就停用。单次封顶，免得一次卡顿就切换
void NativeSession::watch_gpu(double ms) {
    if (gpu_test_ != GpuTest::None) return;
    const double per = std::max(0.0, (cpu_large_ms_ - cpu_small_ms_) / (kProbeLarge - kProbeSmall));
    const double cpu = std::max(cpu_small_ms_ * 0.5, cpu_small_ms_ + per * (n_ - kProbeSmall));
    gpu_ms_ += std::min(ms, cpu * 4);
    cpu_ms_ += cpu;
    if (++watched_ < kWatch) return;
    if (gpu_ms_ > cpu_ms_ * kGpuSlow) { gpu_slow_ = true; return; }
    watched_ = 0;
    gpu_ms_ = cpu_ms_ = 0;
}
#endif

}  // namespace suzu::nn

namespace suzu::infer {

std::shared_ptr<Weights> load_weights(const LoadOptions & opt, std::string * err) {
    return nn::NativeWeights::load(opt, err);
}

#ifdef SUZU_VULKAN
bool gpu_compiled() { return true; }
bool gpu_available() {
    static const bool ok = nn::vulkan_available();
    return ok;
}
#else
bool gpu_compiled() { return false; }
bool gpu_available() { return false; }
#endif

std::unique_ptr<Session> new_session(std::shared_ptr<Weights> weights, const SessionOptions & opt,
                                     std::shared_ptr<Threads> share, std::string * err) {
    auto w = std::static_pointer_cast<nn::NativeWeights>(weights);
    auto pool = std::static_pointer_cast<nn::Pool>(share);
    if (!pool) pool = std::make_shared<nn::Pool>(std::max(1, opt.n_threads), opt.poll);
    auto s = std::make_unique<nn::NativeSession>(std::move(w), opt, std::move(pool));
    if (!s->init(err)) return nullptr;
#ifdef SUZU_VULKAN
    // 测试：一开始就用第几块显卡；late 为准备好了再切过去；swap 为来回切换；fail 为第 3 次解码时显卡出错。都不比速度
    if (const char * test = std::getenv("SUZU_GPU")) {
        using T = nn::NativeSession::GpuTest;
        const bool late = std::strcmp(test, "late") == 0, swap = std::strcmp(test, "swap") == 0,
                   fail = std::strcmp(test, "fail") == 0;
        if (!s->start_gpu(opt, late ? -1 : std::atoi(test), err, swap ? T::Swap : fail ? T::Fail : T::Force)) return nullptr;
    } else if (opt.gpu) {
        s->start_gpu(opt, -1, nullptr);
    }
#endif
    return s;
}

}  // namespace suzu::infer
