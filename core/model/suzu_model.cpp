#include "model/suzu_model.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#if defined(__APPLE__)
#include <Accelerate/Accelerate.h>
#include <mach/mach.h>
#include <pthread.h>
#include <pthread/qos.h>
#endif

#include "ggml-cpu.h"
#include "llama.h"
extern "C" {
#include "sha256/sha256.h"
}
#include "model/gpu_backend.h"
#include "model/prefix_tree.h"
#ifdef SUZU_R8_CACHE
#include "third_party/llama.cpp/suzu_r8_cache.h"
#endif

namespace suzu {

namespace {

double ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

// log-softmax 的归一化项：max 与 log(sum(exp(x - max)))，与旧核心同样用 double 累加
void log_normalizer(const float * logits, int n, float * m_out, double * lse_out) {
    float m = -1e30f;
    double se = 0;
#if defined(__APPLE__)
    float peak;
    vDSP_maxv(logits, 1, &peak, n);
    m = std::max(m, peak);
    // 保留原来的 float 减法和 double 指数、求和。分块限制每条推理线程的栈占用。
    constexpr int chunk = 512;
    double shifted[chunk], values[chunk];
    for (int i = 0; i < n; i += chunk) {
        const int count = std::min(chunk, n - i);
        for (int j = 0; j < count; ++j) shifted[j] = logits[i + j] - m;
        vvexp(values, shifted, &count);
        double sum;
        vDSP_sveD(values, 1, &sum, count);
        se += sum;
    }
#else
    for (int k = 0; k < n; k++) if (logits[k] > m) m = logits[k];
    for (int k = 0; k < n; k++) se += std::exp((double)(logits[k] - m));
#endif
    *m_out = m;
    *lse_out = std::log(se);
}

double log_prob(const float * logits, Token target, float m, double lse) {
    return (double)(logits[target] - m) - lse;
}

// 简单的批次封装：llama_batch 需要成对释放
struct Batch {
    llama_batch b;
    explicit Batch(int n, int n_seq = 1) : b(llama_batch_init(n, 0, n_seq)) { b.n_tokens = 0; }
    ~Batch() { llama_batch_free(b); }
    void add(Token tok, int pos, int seq, bool logits) {
        int i = b.n_tokens++;
        b.token[i] = tok;
        b.pos[i] = pos;
        b.n_seq_id[i] = 1;
        b.seq_id[i][0] = seq;
        b.logits[i] = logits ? 1 : 0;
    }
    // 一个字同时属于多条序列（共享存储下只写一份 KV），seqs 不超过构造时的 n_seq
    void add(Token tok, int pos, const std::vector<int> & seqs, bool logits) {
        int i = b.n_tokens++;
        b.token[i] = tok;
        b.pos[i] = pos;
        b.n_seq_id[i] = (int)seqs.size();
        for (size_t k = 0; k < seqs.size(); k++) b.seq_id[i][k] = seqs[k];
        b.logits[i] = logits ? 1 : 0;
    }
};

// 预热与测速的结果检查：logits 取得到且没有 NaN、无穷（GPU 驱动出错时可能算出垃圾而不报错）
bool logits_ok(const float * p, int n_vocab) {
    if (!p) return false;
    for (int i = 0; i < n_vocab; i++)
        if (!std::isfinite(p[i])) return false;
    return true;
}

// 所有解码都经过这里。测量构建（SUZU_TEST_HOOKS）可按环境变量 SUZU_SLOWDOWN 的倍数拉长每次解码，
// 模拟低频设备：拉长期间工作线程照样被占着，排队与超时的结构与真慢的设备一致。
int decode(llama_context * ctx, const llama_batch & batch) {
#ifdef SUZU_TEST_HOOKS
    static const double factor = [] {
        const char * e = std::getenv("SUZU_SLOWDOWN");
        double f = e ? std::atof(e) : 1.0;
        return f > 1.0 ? f : 1.0;
    }();
    auto t0 = std::chrono::steady_clock::now();
    int rc = llama_decode(ctx, batch);
    if (factor > 1.0) std::this_thread::sleep_for((std::chrono::steady_clock::now() - t0) * (factor - 1.0));
    return rc;
#else
    return llama_decode(ctx, batch);
#endif
}

#if defined(__APPLE__)
// 进程里现有的 pthread。用来找出 ggml_threadpool_new 新建的工作线程：
// llama.cpp 不暴露线程池的线程，新线程在 macOS 上又不继承创建者的 QoS，一律是 DEFAULT
std::vector<pthread_t> current_threads() {
    std::vector<pthread_t> out;
    thread_act_array_t list = nullptr;
    mach_msg_type_number_t n = 0;
    if (task_threads(mach_task_self(), &list, &n) != KERN_SUCCESS) return out;
    for (mach_msg_type_number_t i = 0; i < n; i++) {
        if (pthread_t t = pthread_from_mach_thread_np(list[i])) out.push_back(t);
        mach_port_deallocate(mach_task_self(), list[i]);
    }
    vm_deallocate(mach_task_self(), (vm_address_t)list, n * sizeof(thread_act_t));
    return out;
}

// 解码期间把线程池的工作线程提到调用线程（推理工作线程是 USER_INTERACTIVE）的 QoS，解码完撤销。
// 输入时打分不被降级到能效核，空闲时线程池按系统默认调度
class PoolQosBoost {
public:
    explicit PoolQosBoost(const std::vector<void *> & threads) {
        if (threads.empty()) return;
        const qos_class_t qos = qos_class_self();
        if (qos == QOS_CLASS_UNSPECIFIED || qos == QOS_CLASS_DEFAULT) return;
        for (void * t : threads) {
            if (pthread_override_t o = pthread_override_qos_class_start_np((pthread_t)t, qos, 0)) overrides_.push_back(o);
        }
    }
    ~PoolQosBoost() {
        for (auto o : overrides_) pthread_override_qos_class_end_np(o);
    }
    PoolQosBoost(const PoolQosBoost &) = delete;
    PoolQosBoost & operator=(const PoolQosBoost &) = delete;

private:
    std::vector<pthread_override_t> overrides_;
};
#endif

std::string meta(llama_model * m, const char * key) {
    char buf[128] = {0};
    if (llama_model_meta_val_str(m, key, buf, sizeof buf) < 0) return "";
    return buf;
}

using ModelFile = std::unique_ptr<FILE, decltype(&std::fclose)>;

std::string hash_prefix(ModelFile file) {
    if (std::fseek(file.get(), 0, SEEK_SET) != 0) return {};
    sha256_t ctx;
    sha256_init(&ctx);
    unsigned char buf[32768];
    while (size_t n = std::fread(buf, 1, sizeof buf, file.get())) sha256_update(&ctx, buf, n);
    if (std::ferror(file.get())) return {};
    unsigned char digest[SHA256_DIGEST_SIZE];
    sha256_final(&ctx, digest);
    char prefix[9];
    std::snprintf(prefix, sizeof prefix, "%02x%02x%02x%02x", digest[0], digest[1], digest[2], digest[3]);
    return prefix;
}

}  // namespace

SuzuModel::ContextLayout SuzuModel::plan_context(const ModelOptions & opt, int n_ctx_train) {
    ContextLayout l;
    l.slots = std::max(1, opt.context_slots);
    l.pool = opt.kv_unified ? (opt.prefix_pool > 0 ? opt.prefix_pool : kPrefixPool) : 0;
    const int cands = std::max(2, opt.max_candidates) + 2 * opt.gen_beam + kLatticeSeqs;
    l.seq_max = l.slots + l.pool + cands;
    if (l.seq_max > 256) {   // llama.cpp 的序列上限（LLAMA_MAX_SEQ）
        l.pool = 0;
        l.seq_max = l.slots + cands;
    }
    const bool compact = opt.kv_unified && l.pool > 0 && opt.compact_prefix_max > 0;
    // 主模型按上文槽 n_ctx_train 预留；纠错等紧凑上下文按实际前文上限 + 候选展开上限再加约 20% 碎片余量，向上对齐到 256
    const int cells = compact
        ? (((l.slots + l.pool) * opt.compact_prefix_max + cands) * 12 + 9) / 10
        : (l.slots * n_ctx_train + (cands - kLatticeSeqs) * opt.candidate_max_chars);
    l.n_ctx = opt.kv_unified
        ? ((cells + 255) / 256 * 256)
        : (l.seq_max * (n_ctx_train + opt.candidate_max_chars));
    // llama.cpp 要求输出缓冲（n_batch）不小于序列数；紧凑上下文同时按单轮最大批大小收紧，降低 compute 缓冲占用
    int batch_need = std::max(n_ctx_train, l.seq_max);
    if (compact) {
        const int max_chunk = std::max(l.seq_max, (int)kPrefixPerChunk * opt.compact_prefix_max + cands);
        batch_need = std::min(batch_need, ((max_chunk + 63) / 64) * 64);
    }
    l.n_batch = batch_need;
    return l;
}

std::unique_ptr<SuzuModel> SuzuModel::load(const ModelOptions & opt, std::string * err) {
    std::unique_ptr<SuzuModel> self(new SuzuModel());
    self->opt_ = opt;
    if (!self->vocab_.load(opt.vocab_path, err)) return nullptr;

    // 先检测设备（会登记 Vulkan、自己拿注册表锁），再持锁加载：llama.cpp 加载时遍历 ggml 后端注册表
    const GpuProbe * gp = opt.use_gpu ? &gpu_probe() : nullptr;
    std::unique_lock<std::mutex> registry_lock(ggml_registry_mutex());
    llama_backend_init();
    llama_model_params mp = llama_model_default_params();
    mp.load_mode = LLAMA_LOAD_MODE_MMAP;
    // 默认只用 CPU。显式给空设备列表：检测过设备后 Vulkan 已登记在进程里，不给列表时 llama.cpp 会带上所有 GPU，
    // 大批次还会自动把算子搬到 GPU。硬件加速（ime-188）打开且有可用独显时，整个模型放到那块显卡上
    static ggml_backend_dev_t no_devices[1] = {nullptr};
    ggml_backend_dev_t gpu_devices[2] = {nullptr, nullptr};
    mp.n_gpu_layers = 0;
    mp.devices = no_devices;
    if (gp) {
        if (!gp->supported) {
            if (err) *err = "gpu unavailable: " + gp->reason;
            return nullptr;
        }
        gpu_devices[0] = gp->dev;
        mp.devices = gpu_devices;
        mp.n_gpu_layers = 999;
        self->on_gpu_ = true;
    }
    mp.use_extra_bufts = opt.repack && !opt.use_gpu;
#ifdef SUZU_R8_CACHE
    R8Cache cache(mp.use_extra_bufts, opt.model_path, mp.load_mode == LLAMA_LOAD_MODE_MMAP);
#endif
    ModelFile file(nullptr, &std::fclose);
    llama_model * raw_model = nullptr;
    if (opt.identify_model) {
        file.reset(std::fopen(opt.model_path.c_str(), "rb"));
        if (file) raw_model = llama_model_load_from_file_ptr(file.get(), mp);
    } else {
        raw_model = llama_model_load_from_file(opt.model_path.c_str(), mp);
    }
    registry_lock.unlock();   // init_context 自己再拿
    if (!raw_model) {
        if (err) *err = "model unreadable: " + opt.model_path;
        return nullptr;
    }
#ifdef SUZU_R8_CACHE
    self->weights_.reset(raw_model, [owners = cache.owners](llama_model * m) { llama_model_free(m); });
#else
    self->weights_.reset(raw_model, llama_model_free);
#endif
    self->model_ = self->weights_.get();
    std::string arch = meta(self->model_, "general.architecture");
    self->n_vocab_ = llama_vocab_n_tokens(llama_model_get_vocab(self->model_));
    self->n_ctx_train_ = llama_model_n_ctx_train(self->model_);
    if (arch != "gpt2") {
        if (err) *err = "not a Suzu model (architecture " + arch + ")";
        return nullptr;
    }
    // 护栏：词表行数必须等于模型的词表大小，否则说明模型与词表不配套，打分毫无意义
    if ((size_t)self->n_vocab_ != self->vocab_.size()) {
        if (err) *err = "vocab has " + std::to_string(self->vocab_.size()) + " entries but model has " + std::to_string(self->n_vocab_);
        return nullptr;
    }
    if (!self->init_context(nullptr, err)) return nullptr;
    if (file) {
        self->identity_.name = meta(self->model_, "general.name");
        self->identity_.layers = llama_model_n_layer(self->model_);
        self->identity_.vocab_size = self->n_vocab_;
        // Hash the handle used by llama: the path may already refer to a replacement.
        try {
            self->identity_.hash = std::async(std::launch::async, hash_prefix, std::move(file)).share();
        } catch (const std::system_error &) {
            // Thread creation failed; metadata and inference remain available.
        }
    }
    return self;
}

std::unique_ptr<SuzuModel> SuzuModel::clone_context(const ModelOptions & opt, bool share_threadpool,
                                                    std::string * err) const {
    if (!weights_) {
        if (err) *err = "no model";
        return nullptr;
    }
    std::unique_ptr<SuzuModel> child(new SuzuModel());
    child->opt_ = opt;
    child->vocab_ = vocab_;
    child->weights_ = weights_;
    child->model_ = weights_.get();
    child->identity_ = identity_;
    child->n_vocab_ = n_vocab_;
    child->n_ctx_train_ = n_ctx_train_;
    child->on_gpu_ = on_gpu_;   // 权重在哪，新上下文就在哪
    if (!child->init_context(share_threadpool ? this : nullptr, err)) return nullptr;
    return child;
}

bool SuzuModel::init_context(const SuzuModel * thread_parent, std::string * err) {
    const ContextLayout layout = plan_context(opt_, n_ctx_train_);
    llama_context_params cp = llama_context_default_params();
    cp.n_seq_max = (uint32_t)layout.seq_max;
    cp.kv_unified = opt_.kv_unified;
    cp.n_ctx = (uint32_t)layout.n_ctx;
    cp.n_batch = (uint32_t)layout.n_batch;
    cp.n_ubatch = cp.n_batch;
    cp.n_threads = opt_.n_threads;
    cp.n_threads_batch = opt_.n_threads;
    cp.no_perf = true;
    {
        std::lock_guard<std::mutex> lk(ggml_registry_mutex());   // 建上下文时 llama.cpp 遍历后端注册表
        ctx_ = llama_init_from_model(model_, cp);
    }
    if (!ctx_) {
        if (err) *err = "cannot create context";
        return false;
    }

    if (opt_.persistent_threads) {
        if (thread_parent && thread_parent->pool_) {
            pool_ = thread_parent->pool_;
            pool_threads_ = thread_parent->pool_threads_;
        } else {
            // llama.cpp 不给线程池时，每次解码都临时创建并回收 n_threads 个线程；常驻的线程池省掉这笔开销与调度抖动
            ggml_threadpool_params tp = ggml_threadpool_params_default(opt_.n_threads);
            tp.poll = (uint32_t)std::max(0, std::min(100, opt_.poll));
#if defined(__APPLE__)
            const auto before = current_threads();
#endif
            ggml_threadpool * raw_tp = ggml_threadpool_new(&tp);
            if (raw_tp) pool_.reset(raw_tp, ggml_threadpool_free);
#if defined(__APPLE__)
            if (pool_) {
                for (pthread_t t : current_threads()) {
                    if (std::find(before.begin(), before.end(), t) == before.end()) pool_threads_.push_back((void *)t);
                }
            }
#endif
        }
        if (pool_) llama_attach_threadpool(ctx_, pool_.get(), pool_.get());
    }
    active_threads_ = opt_.n_threads;

    slots_.resize((size_t)layout.slots);
    for (int i = 0; i < layout.slots; i++) slots_[i].seq = i;
    pool_seqs_.resize((size_t)layout.pool);
    for (int i = 0; i < layout.pool; i++) pool_seqs_[i].seq = layout.slots + i;
    free_seqs_.clear();
    for (int s = layout.seq_max - 1; s >= layout.slots + layout.pool; s--) free_seqs_.push_back(s);
    if (on_gpu_ && !warmup(layout)) {
        if (err) *err = "gpu warmup failed";
        return false;
    }
    return true;
}

// GPU 后端第一次遇到某种批大小时才编译对应的管线，单次解码要 230～1380 ms（RTX 5070，ime-183），
// 会让打分超时、AI 被暂停。上下文建好后按各种批大小先解码一遍，把管线编完，再清空 KV。
// 位置编码只有 n_ctx_train 行：大批次分摊到多条序列，每条序列内的位置不超过 n_ctx_train
bool SuzuModel::warmup(const ContextLayout & layout) {
#ifdef SUZU_TEST_HOOKS
    // 测量构建：SUZU_TEST_GPU_FAIL=warmup 模拟 GPU 预热失败（=measure 见 measure_decode_ms），验证退回 CPU
    if (const char * e = std::getenv("SUZU_TEST_GPU_FAIL"); e && std::string(e) == "warmup") return false;
#endif
    const auto t0 = std::chrono::steady_clock::now();
    const int nb = layout.n_batch;
    const int T = std::max(2, n_ctx_train_);
    std::vector<int> sizes;
    // 小批次逐个都要走一遍：ggml-vulkan 的矩阵向量乘按列数（1～8）各有一份管线，漏掉的列数会在打字时现编，
    // 每份 250～450 ms（RTX 5070、驱动缓存为空时，ime-188）。16 以上按 1.5 倍递增
    for (int n = 1; n <= nb; n = n < 16 ? n + 1 : n * 3 / 2) sizes.push_back(n);
    if (sizes.empty() || sizes.back() != nb) sizes.push_back(nb);
    for (int n : sizes) {
        for (int variant = 0; variant < 4; variant++) {
            if (opt_.cancel && opt_.cancel->load(std::memory_order_relaxed)) return false;
            const bool all_logits = variant & 1;
            const int pre = (variant & 2) ? std::min(8, T / 2) : 0;
            const int span = T - pre;
            const int n_seqs = (n + span - 1) / span;
            if (n_seqs > layout.seq_max || pre * n_seqs + n > layout.n_ctx || pre * n_seqs > nb) continue;
            llama_memory_clear(llama_get_memory(ctx_), false);
            if (pre > 0) {
                Batch p(pre * n_seqs);
                for (int s = 0; s < n_seqs; s++)
                    for (int i = 0; i < pre; i++) p.add(1, i, s, i == pre - 1);
                if (decode(ctx_, p.b) != 0) return false;
            }
            Batch b(n);
            for (int i = 0; i < n; i++) b.add(1, pre + i % span, i / span, all_logits || i == n - 1);
            if (decode(ctx_, b.b) != 0) return false;
        }
    }
    llama_synchronize(ctx_);   // GPU 解码是异步的：等它真的算完，出错也在这里暴露
    if (!logits_ok(llama_get_logits_ith(ctx_, -1), n_vocab_)) return false;
    llama_memory_clear(llama_get_memory(ctx_), false);
    warmup_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

// 硬件加速测速：用固定的几种小批次各解码若干次，返回单次解码耗时的中位数（毫秒），任何一次解码失败返回 -1。
// 计时口径与正常打分一致：解码后等计算完成并取回 logits（GPU 上 llama_decode 返回时不一定算完）。
// 引擎拿同一模型的 GPU 实例与临时 CPU 实例各测一次，GPU 不比 CPU 快就不用（ime-188）
double SuzuModel::measure_decode_ms() {
#ifdef SUZU_TEST_HOOKS
    if (const char * e = std::getenv("SUZU_TEST_GPU_FAIL"); on_gpu_ && e && std::string(e) == "measure") return -1;
#endif
    const ContextLayout layout = plan_context(opt_, n_ctx_train_);
    const int T = std::max(2, n_ctx_train_);
    const int pre = std::min(8, T / 2);
    std::vector<double> times;
    for (int rep = 0; rep < 6; rep++) {
        for (int n : {2, 4, 8, 16}) {
            if (opt_.cancel && opt_.cancel->load(std::memory_order_relaxed)) return -1;
            if (pre + n > T || pre + n > layout.n_ctx) continue;
            llama_memory_clear(llama_get_memory(ctx_), false);
            Batch p(pre);
            for (int i = 0; i < pre; i++) p.add(1 + i, i, 0, i == pre - 1);
            if (decode_batch(p.b) != 0) return -1;
            llama_synchronize(ctx_);   // 前缀算完再开始计时
            Batch b(n);
            for (int i = 0; i < n; i++) b.add(2 + i, pre + i, 0, true);
            const auto t0 = std::chrono::steady_clock::now();
            if (decode_batch(b.b) != 0) return -1;
            llama_synchronize(ctx_);
            const float * last = llama_get_logits_ith(ctx_, n - 1);
            times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            if (!logits_ok(last, n_vocab_)) return -1;
        }
    }
    llama_memory_clear(llama_get_memory(ctx_), false);
    if (times.empty()) return -1;
    std::nth_element(times.begin(), times.begin() + times.size() / 2, times.end());
    return times[times.size() / 2];
}

void SuzuModel::set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats) {
    abort_flag_ = flag;
    beats_ = beats;
    if (!ctx_) return;
    if (!flag && !beats) {
        llama_set_abort_callback(ctx_, nullptr, nullptr);
        return;
    }
    llama_set_abort_callback(ctx_, [](void * data) -> bool {
        auto * self = static_cast<SuzuModel *>(data);
        if (self->beats_) self->beats_->fetch_add(1, std::memory_order_relaxed);
        return self->abort_flag_ && self->abort_flag_->load(std::memory_order_relaxed);
    }, this);
}

SuzuModel::~SuzuModel() {
    if (ctx_) {
        if (pool_) llama_detach_threadpool(ctx_);
        llama_free(ctx_);
    }
    pool_.reset();
    weights_.reset();
}

int SuzuModel::acquire_seq() {
    if (free_seqs_.empty()) return -1;
    int s = free_seqs_.back();
    free_seqs_.pop_back();
    return s;
}

void SuzuModel::release_seq(int seq) {
    llama_memory_seq_rm(llama_get_memory(ctx_), seq, -1, -1);
    free_seqs_.push_back(seq);
}

int SuzuModel::select_threads(const ModelOptions & opt, int n_tokens) {
    const int cap = std::max(1, opt.n_threads);
    if (opt.small_batch_threads > 0 && opt.small_batch_threads < cap &&
        opt.small_batch_max_tokens > 0 && n_tokens <= opt.small_batch_max_tokens) {
        return opt.small_batch_threads;
    }
    return cap;
}

int SuzuModel::decode_batch(const llama_batch & batch) {
    const int target = select_threads(opt_, batch.n_tokens);
    if (target != active_threads_) {
        llama_set_n_threads(ctx_, target, target);
        active_threads_ = target;
    }
#if defined(__APPLE__)
    PoolQosBoost boost(pool_threads_);
#endif
    return decode(ctx_, batch);
}

void SuzuModel::reset() {
    llama_memory_clear(llama_get_memory(ctx_), false);
    for (auto & s : slots_) { s.valid = false; s.tokens.clear(); s.logits.clear(); }
    for (auto & s : pool_seqs_) { s.valid = false; s.tokens.clear(); s.logits.clear(); }
    int fixed = (int)(slots_.size() + pool_seqs_.size());
    int seq_max = fixed + seq_pool();
    free_seqs_.clear();
    for (int s = seq_max - 1; s >= fixed; s--) free_seqs_.push_back(s);
}

bool SuzuModel::has_context(const TokenSeq & ctx) const {
    for (auto & s : slots_) if (s.valid && s.tokens == ctx) return true;
    return false;
}

int SuzuModel::ensure_context(const TokenSeq & ctx, DecodeStats * st) {
    if (ctx.empty() || (int)ctx.size() > n_ctx_train_) return -1;
    tick_++;
    // 1. 完全命中
    for (size_t i = 0; i < slots_.size(); i++) {
        if (slots_[i].valid && slots_[i].tokens == ctx) {
            slots_[i].last_use = tick_;
            if (st) st->ctx_hit = true;
            return (int)i;
        }
    }
    // 2. 来源与目标分开选。
    //    来源：与新上文共享前缀最长的有效槽。绝对位置编码：只有从位置 0 起相同的前缀才能复用
    //    （上文超过 30 字后窗口滑动，前缀从第 1 个字起就变了，通常只剩句首符可复用）。
    //    目标：最久没用的槽（空槽优先），所以最近使用的那段上文不会被覆盖。旧做法直接改写来源槽，
    //    两段只共享句首符的上文（例如第一阶段与第二阶段的上文）交替出现时，每次都要整段重算。
    //    目标就是来源时原地增量。不是同一个槽时，先清空目标，再把公共前缀的 KV 复制过去（共享存储下只是打标记，不搬数据）。
    int src = -1;
    size_t src_keep = 0;
    if (opt_.incremental) {
        for (size_t i = 0; i < slots_.size(); i++) {
            if (!slots_[i].valid) continue;
            const TokenSeq & t = slots_[i].tokens;
            size_t k = 0;
            while (k < t.size() && k < ctx.size() && t[k] == ctx[k]) k++;
            if (k > src_keep) { src_keep = k; src = (int)i; }
        }
    }
    int best = 0;
    for (size_t i = 1; i < slots_.size(); i++) {
        const auto & a = slots_[i], & b = slots_[best];
        if (!a.valid && b.valid) best = (int)i;
        else if (a.valid == b.valid && a.last_use < b.last_use) best = (int)i;
    }
    // 末位要重新解码才拿得到它的 logits（新上文是旧上文的前缀时，例如退格）
    size_t keep = src < 0 ? 0 : std::min(src_keep, ctx.size() - 1);
    ContextSlot & slot = slots_[best];
    auto * mem = llama_get_memory(ctx_);
    if (src == best) {
        llama_memory_seq_rm(mem, slot.seq, (llama_pos)keep, -1);
    } else {
        llama_memory_seq_rm(mem, slot.seq, -1, -1);
        if (keep > 0) llama_memory_seq_cp(mem, slots_[src].seq, slot.seq, 0, (llama_pos)keep);
    }
    slot.valid = false;

    auto t0 = std::chrono::steady_clock::now();
    Batch batch((int)(ctx.size() - keep));
    for (size_t j = keep; j < ctx.size(); j++) batch.add(ctx[j], (int)j, slot.seq, j + 1 == ctx.size());
    int rc = decode_batch(batch.b);
    if (st) {
        st->ctx_ms += ms_since(t0);
        st->ctx_tokens += (int)(ctx.size() - keep);
        st->decode_calls++;
        st->ctx_partial = keep > 1;   // 只复用句首符的算整段解码
    }
    float * lg = rc == 0 ? llama_get_logits_ith(ctx_, batch.b.n_tokens - 1) : nullptr;
    if (!lg) {
        llama_memory_seq_rm(mem, slot.seq, -1, -1);
        slot.tokens.clear();
        return -1;
    }
    slot.tokens = ctx;
    slot.logits.assign(lg, lg + n_vocab_);
    slot.valid = true;
    slot.last_use = tick_;
    return best;
}

bool SuzuModel::prepare(const TokenSeq & ctx, DecodeStats * st) {
    return ensure_context(ctx, st) >= 0;
}

bool SuzuModel::score(const TokenSeq & ctx, const std::vector<TokenSeq> & cands, std::vector<double> * out,
                      DecodeStats * st) {
    out->assign(cands.size(), -1e10);
    if (cands.empty()) return true;
    if ((int)cands.size() > opt_.max_candidates) return false;
    int si = ensure_context(ctx, st);
    if (si < 0) return false;
    const ContextSlot & slot = slots_[si];
    const int ctx_len = (int)ctx.size();
    const int max_chars = std::min(opt_.candidate_max_chars, n_ctx_train_ - ctx_len);
    if (max_chars < 1) return false;

    PrefixTree tree(cands, max_chars, opt_.share_prefix);
    const auto & nodes = tree.nodes();
    std::vector<double> lp(nodes.size(), 0.0);   // 从根到该节点的对数概率和

    // 第 1 个字：直接用上文末位的 logits
    {
        float m; double lse;
        log_normalizer(slot.logits.data(), n_vocab_, &m, &lse);
        for (int ch : nodes[0].children) lp[ch] = log_prob(slot.logits.data(), nodes[ch].token, m, lse);
    }

    // 逐层：有子节点的节点需要送进模型，拿到它之后一个字的分布。
    // 每个待解码节点占一条序列：同一父节点的第一个子节点沿用父节点的序列，其余的从父节点复制（共享存储时只是打标记）。
    struct Pending { int node; int seq; };
    std::vector<Pending> frontier;
    auto * mem = llama_get_memory(ctx_);
    bool ok = true;
    for (int ch : nodes[0].children) {
        if (nodes[ch].children.empty()) continue;
        int s = acquire_seq();
        if (s < 0) { ok = false; break; }
        llama_memory_seq_cp(mem, slot.seq, s, -1, -1);
        frontier.push_back({ch, s});
    }

    auto t0 = std::chrono::steady_clock::now();
    while (ok && !frontier.empty()) {
        Batch batch((int)frontier.size());
        for (auto & p : frontier) batch.add(nodes[p.node].token, ctx_len + nodes[p.node].depth - 1, p.seq, true);
        int rc = decode_batch(batch.b);
        if (st) { st->decode_calls++; st->cand_tokens += (int)frontier.size(); }
        if (rc != 0) { ok = false; break; }

        std::vector<Pending> next;
        for (size_t k = 0; k < frontier.size() && ok; k++) {
            const Pending & p = frontier[k];
            const float * lg = llama_get_logits_ith(ctx_, (int)k);
            if (!lg) { ok = false; break; }
            float m; double lse;
            log_normalizer(lg, n_vocab_, &m, &lse);
            bool seq_taken = false;
            for (int ch : nodes[p.node].children) {
                lp[ch] = lp[p.node] + log_prob(lg, nodes[ch].token, m, lse);
                if (nodes[ch].children.empty()) continue;
                if (!seq_taken) { next.push_back({ch, p.seq}); seq_taken = true; continue; }
                int s = acquire_seq();
                if (s < 0) { ok = false; break; }
                llama_memory_seq_cp(mem, p.seq, s, -1, -1);   // 在追加子节点之前复制，副本里只有到 p 为止的路径
                next.push_back({ch, s});
            }
            if (!seq_taken) release_seq(p.seq);
        }
        if (!ok) break;   // 用到的序列由下面的 reset() 统一归还
        frontier.swap(next);
    }
    if (st) st->cand_ms += ms_since(t0);

    if (!ok) {
        reset();   // 失败自愈：清掉全部 KV 与上文缓存，下一次从头解码
        return false;
    }
    for (size_t i = 1; i < nodes.size(); i++)
        for (int ci : nodes[i].ends_here) (*out)[ci] = lp[i];
    return true;
}

bool SuzuModel::score_groups(const std::vector<ScoreGroup> & groups, std::vector<std::vector<double>> * out,
                             DecodeStats * st) {
    out->assign(groups.size(), {});
    for (size_t g = 0; g < groups.size(); g++) (*out)[g].assign(groups[g].words->size(), -1e10);
    if (!supports_groups()) return false;
    // 分轮：一轮内的前文不超过 kPrefixPerChunk 条，词展开需要的序列不超过空闲序列数
    size_t g0 = 0;
    while (g0 < groups.size()) {
        std::vector<const TokenSeq *> pre;
        size_t need = 0, g1 = g0;
        while (g1 < groups.size()) {
            const TokenSeq & p = *groups[g1].prefix;
            if (p.empty() || (int)p.size() >= n_ctx_train_ || (int)groups[g1].words->size() > opt_.max_candidates) {
                reset();
                return false;
            }
            const int max_chars = std::min(opt_.candidate_max_chars, n_ctx_train_ - (int)p.size());
            const size_t n = (size_t)PrefixTree(*groups[g1].words, max_chars, true).decode_count();
            bool seen = false;
            for (auto * q : pre) if (*q == p) { seen = true; break; }
            if (g1 > g0 && ((!seen && pre.size() >= kPrefixPerChunk) || need + n > free_seqs_.size())) break;
            if (!seen) pre.push_back(&p);
            need += n;
            g1++;
        }
        if (need > free_seqs_.size()) {
            // 单组超限（如超长词）：拆分成小块再算，不直接整次失败
            const auto & grp = groups[g0];
            const size_t total = grp.words->size();
            const int max_chars = std::min(opt_.candidate_max_chars, n_ctx_train_ - (int)grp.prefix->size());
            size_t off = 0;
            while (off < total) {
                size_t cnt = 1;
                while (off + cnt < total) {
                    std::vector<TokenSeq> sub(grp.words->begin() + (long)off, grp.words->begin() + (long)(off + cnt + 1));
                    if ((size_t)PrefixTree(sub, max_chars, true).decode_count() > free_seqs_.size()) break;
                    cnt++;
                }
                std::vector<TokenSeq> sub(grp.words->begin() + (long)off, grp.words->begin() + (long)(off + cnt));
                if ((size_t)PrefixTree(sub, max_chars, true).decode_count() > free_seqs_.size()) { reset(); return false; }
                std::vector<ScoreGroup> one{{grp.prefix, &sub}};
                std::vector<std::vector<double>> sub_out(1, std::vector<double>(cnt, -1e10));
                if (!score_groups_chunk(one, 0, 1, &sub_out, st)) {
                    const bool aborted = abort_flag_ && abort_flag_->load(std::memory_order_relaxed);
                    reset();
                    if (aborted || !score_groups_chunk(one, 0, 1, &sub_out, st)) { reset(); return false; }
                }
                for (size_t k = 0; k < cnt; k++) (*out)[g0][off + k] = sub_out[0][k];
                off += cnt;
            }
            g0 = g1;
            continue;
        }
        if (!score_groups_chunk(groups, g0, g1, out, st)) {
            const bool aborted = abort_flag_ && abort_flag_->load(std::memory_order_relaxed);
            reset();
            if (aborted || !score_groups_chunk(groups, g0, g1, out, st)) {
                reset();
                return false;
            }
        }
        g0 = g1;
    }
    return true;
}

bool SuzuModel::score_groups_chunk(const std::vector<ScoreGroup> & groups, size_t g0, size_t g1,
                                   std::vector<std::vector<double>> * out, DecodeStats * st) {
    auto * mem = llama_get_memory(ctx_);
    tick_++;
    // 1. 解析前文：每条前文落到一个上文槽或前文池条目上，缺的字合成一次解码
    std::vector<const ContextSlot *> slot_of(g1 - g0, nullptr);
    std::vector<char> busy(pool_seqs_.size(), 0);   // 本轮用到的池条目（作结果或作来源）不能被覆盖
    struct Ext { int entry; const TokenSeq * tokens; size_t keep; int src_seq; };
    std::vector<Ext> exts;
    auto find_exact = [&](const TokenSeq & p) -> const ContextSlot * {
        for (size_t i = 0; i < pool_seqs_.size(); i++)
            if (pool_seqs_[i].valid && pool_seqs_[i].tokens == p) { busy[i] = 1; pool_seqs_[i].last_use = tick_; return &pool_seqs_[i]; }
        for (auto & s : slots_) if (s.valid && s.tokens == p) return &s;
        return nullptr;
    };
    // 先认领完全命中的，再给缺的找来源和目标，避免目标覆盖掉同一轮别的前文要用的条目
    std::vector<const TokenSeq *> missing;
    for (size_t g = g0; g < g1; g++) {
        const TokenSeq & p = *groups[g].prefix;
        if ((slot_of[g - g0] = find_exact(p))) continue;
        bool dup = false;
        for (auto * q : missing) if (*q == p) { dup = true; break; }
        if (!dup) missing.push_back(&p);
    }
    struct Plan { const TokenSeq * p; int src_pool; const ContextSlot * src; size_t keep; };
    std::vector<Plan> plans;
    for (auto * pp : missing) {
        const TokenSeq & p = *pp;
        Plan pl{pp, -1, nullptr, 0};
        auto lcp = [&](const ContextSlot & s) {
            size_t k = 0;
            while (k < s.tokens.size() && k < p.size() && s.tokens[k] == p[k]) k++;
            return k;
        };
        for (size_t i = 0; i < pool_seqs_.size(); i++) {
            if (!pool_seqs_[i].valid) continue;
            size_t k = lcp(pool_seqs_[i]);
            if (k > pl.keep) { pl.keep = k; pl.src_pool = (int)i; pl.src = &pool_seqs_[i]; }
        }
        for (auto & s : slots_) {
            if (!s.valid) continue;
            size_t k = lcp(s);
            if (k > pl.keep) { pl.keep = k; pl.src_pool = -1; pl.src = &s; }
        }
        pl.keep = std::min(pl.keep, p.size() - 1);   // 末位要重新解码才拿得到它的 logits
        if (pl.src_pool >= 0) busy[(size_t)pl.src_pool] = 1;
        plans.push_back(pl);
    }
    for (auto & pl : plans) {
        int best = -1;
        for (size_t i = 0; i < pool_seqs_.size(); i++) {
            if (busy[i]) continue;
            if (best < 0) { best = (int)i; continue; }
            const auto & a = pool_seqs_[i], & b = pool_seqs_[(size_t)best];
            if ((!a.valid && b.valid) || (a.valid == b.valid && a.last_use < b.last_use)) best = (int)i;
        }
        if (best < 0) return false;
        busy[(size_t)best] = 1;
        ContextSlot & dst = pool_seqs_[(size_t)best];
        llama_memory_seq_rm(mem, dst.seq, -1, -1);
        if (pl.keep > 0) llama_memory_seq_cp(mem, pl.src->seq, dst.seq, 0, (llama_pos)pl.keep);
        dst.valid = false;
        dst.tokens = *pl.p;
        dst.last_use = tick_;
        exts.push_back({best, pl.p, pl.keep, pl.src ? pl.src->seq : -1});
    }
    // 每组的前文：完全命中的上文槽或池条目，或本轮新解码的第 k 条（ext_of）
    std::vector<int> ext_of(g1 - g0, -1);
    for (size_t g = g0; g < g1; g++) {
        if (slot_of[g - g0]) continue;
        for (size_t k = 0; k < exts.size(); k++)
            if (*exts[k].tokens == *groups[g].prefix) { ext_of[g - g0] = (int)k; break; }
        if (ext_of[g - g0] < 0) return false;
        slot_of[g - g0] = &pool_seqs_[(size_t)exts[(size_t)ext_of[g - g0]].entry];
    }

    // 2. 各组的词建前缀树。第一次解码同时算前文的新增字和各组词的第一层：新增字除了写进池条目，
    //    也写进以它为前文的候选序列（候选序列先从来源复制公共前缀），候选的第一个字排在新增字之后。
    //    这样每个位置少一次串行解码。之后各组按层合批
    struct GroupTree { PrefixTree tree; std::vector<double> lp; int ctx_len; };
    std::vector<GroupTree> trees;
    trees.reserve(g1 - g0);
    for (size_t g = g0; g < g1; g++) {
        const int ctx_len = (int)groups[g].prefix->size();
        const int max_chars = std::min(opt_.candidate_max_chars, n_ctx_train_ - ctx_len);
        trees.push_back({PrefixTree(*groups[g].words, max_chars, true), {}, ctx_len});
        trees.back().lp.assign(trees.back().tree.nodes().size(), 0.0);
    }
    struct Pending { size_t g; int node; int seq; int idx; };
    std::vector<Pending> frontier;
    auto open_first_layer = [&]() -> bool {
        for (size_t g = g0; g < g1; g++) {
            const auto & nodes = trees[g - g0].tree.nodes();
            const int k = ext_of[g - g0];
            for (int ch : nodes[0].children) {
                if (nodes[ch].children.empty()) continue;
                int q = acquire_seq();
                if (q < 0) return false;
                if (k >= 0) {
                    const Ext & e = exts[(size_t)k];
                    if (e.keep > 0) llama_memory_seq_cp(mem, e.src_seq, q, 0, (llama_pos)e.keep);
                } else {
                    llama_memory_seq_cp(mem, slot_of[g - g0]->seq, q, -1, -1);
                }
                frontier.push_back({g - g0, ch, q, -1});
            }
        }
        return true;
    };
    auto t0 = std::chrono::steady_clock::now();
    int n_ext = 0;
    for (auto & e : exts) n_ext += (int)(e.tokens->size() - e.keep);
    if (!open_first_layer()) return false;
    bool have_logits = false;
    if (n_ext > 0 || !frontier.empty()) {
        std::vector<std::vector<int>> ext_seqs(exts.size());
        for (size_t k = 0; k < exts.size(); k++) ext_seqs[k].push_back(pool_seqs_[(size_t)exts[k].entry].seq);
        for (auto & p : frontier) if (ext_of[p.g] >= 0) ext_seqs[(size_t)ext_of[p.g]].push_back(p.seq);
        size_t n_seq = 1;
        for (auto & v : ext_seqs) n_seq = std::max(n_seq, v.size());
        Batch batch(n_ext + (int)frontier.size(), (int)n_seq);
        std::vector<int> last(exts.size());
        for (size_t k = 0; k < exts.size(); k++) {
            const auto & e = exts[k];
            for (size_t j = e.keep; j < e.tokens->size(); j++) batch.add((*e.tokens)[j], (int)j, ext_seqs[k], j + 1 == e.tokens->size());
            last[k] = batch.b.n_tokens - 1;
        }
        for (auto & p : frontier) {
            const auto & nd = trees[p.g].tree.nodes()[(size_t)p.node];
            p.idx = batch.b.n_tokens;
            batch.add(nd.token, trees[p.g].ctx_len + nd.depth - 1, p.seq, true);
        }
        int rc = decode_batch(batch.b);
        if (st) { st->ctx_ms += ms_since(t0); st->ctx_tokens += n_ext; st->cand_tokens += (int)frontier.size(); st->decode_calls++; }
        if (rc != 0) return false;
        for (size_t k = 0; k < exts.size(); k++) {
            const float * lg = llama_get_logits_ith(ctx_, last[k]);
            if (!lg) return false;
            ContextSlot & dst = pool_seqs_[(size_t)exts[k].entry];
            dst.logits.assign(lg, lg + n_vocab_);
            dst.valid = true;
        }
        have_logits = !frontier.empty();
    }
    // 第 1 个字：用前文末位的 logits
    for (size_t g = g0; g < g1; g++) {
        const ContextSlot & s = *slot_of[g - g0];
        auto & gt = trees[g - g0];
        const auto & nodes = gt.tree.nodes();
        float m; double lse;
        log_normalizer(s.logits.data(), n_vocab_, &m, &lse);
        for (int ch : nodes[0].children) gt.lp[ch] = log_prob(s.logits.data(), nodes[ch].token, m, lse);
    }
    auto t1 = std::chrono::steady_clock::now();
    bool ok = true;
    while (ok && !frontier.empty()) {
        if (!have_logits) {
            Batch batch((int)frontier.size());
            for (size_t k = 0; k < frontier.size(); k++) {
                auto & p = frontier[k];
                const auto & nd = trees[p.g].tree.nodes()[(size_t)p.node];
                p.idx = (int)k;
                batch.add(nd.token, trees[p.g].ctx_len + nd.depth - 1, p.seq, true);
            }
            int rc = decode_batch(batch.b);
            if (st) { st->decode_calls++; st->cand_tokens += (int)frontier.size(); }
            if (rc != 0) { ok = false; break; }
        }
        have_logits = false;
        std::vector<Pending> next;
        for (size_t k = 0; k < frontier.size() && ok; k++) {
            const Pending & p = frontier[k];
            auto & gt = trees[p.g];
            const auto & nodes = gt.tree.nodes();
            const float * lg = llama_get_logits_ith(ctx_, p.idx);
            if (!lg) { ok = false; break; }
            float m; double lse;
            log_normalizer(lg, n_vocab_, &m, &lse);
            bool seq_taken = false;
            for (int ch : nodes[(size_t)p.node].children) {
                gt.lp[ch] = gt.lp[p.node] + log_prob(lg, nodes[ch].token, m, lse);
                if (nodes[ch].children.empty()) continue;
                if (!seq_taken) { next.push_back({p.g, ch, p.seq, -1}); seq_taken = true; continue; }
                int q = acquire_seq();
                if (q < 0) { ok = false; break; }
                llama_memory_seq_cp(mem, p.seq, q, -1, -1);
                next.push_back({p.g, ch, q, -1});
            }
            if (!seq_taken) release_seq(p.seq);
        }
        frontier.swap(next);
    }
    if (st) st->cand_ms += ms_since(t1);
    if (!ok) return false;   // 用到的序列由调用方的 reset() 统一归还
    for (size_t g = g0; g < g1; g++) {
        const auto & gt = trees[g - g0];
        const auto & nodes = gt.tree.nodes();
        for (size_t i = 1; i < nodes.size(); i++)
            for (int ci : nodes[i].ends_here) (*out)[g][(size_t)ci] = gt.lp[i];
    }
    return true;
}

bool SuzuModel::generate(const TokenSeq & ctx, const std::vector<TokenSeq> & words, int beam, std::vector<double> * out,
                         DecodeStats * st) {
    out->assign(words.size(), kNotReached);
    if (words.empty()) return true;
    beam = std::min(beam, opt_.gen_beam);
    if (beam < 1) return false;
    int si = ensure_context(ctx, st);
    if (si < 0) return false;
    const ContextSlot & slot = slots_[si];
    const int ctx_len = (int)ctx.size();
    const int max_chars = std::min(opt_.candidate_max_chars, n_ctx_train_ - ctx_len);
    if (max_chars < 1) return false;

    const auto tree = shared_word_tree(words, max_chars);   // 联想候选池的树只建一次
    const auto & nodes = tree->nodes();
    std::vector<double> lp(nodes.size(), kNotReached);
    lp[0] = 0;

    // 在有子节点的候选节点里取对数概率最高的 beam 个
    auto pick = [&](std::vector<int> cand) {
        size_t k = std::min(cand.size(), (size_t)beam);
        std::partial_sort(cand.begin(), cand.begin() + (long)k, cand.end(), [&](int a, int b) { return lp[a] > lp[b]; });
        cand.resize(k);
        return cand;
    };

    {   // 第 1 个字：上文末位的 logits 已在缓存里，不需要解码
        float m; double lse;
        log_normalizer(slot.logits.data(), n_vocab_, &m, &lse);
        for (int ch : nodes[0].children) lp[ch] = log_prob(slot.logits.data(), nodes[ch].token, m, lse);
    }
    struct Pending { int node; int seq; };
    std::vector<Pending> frontier;
    auto * mem = llama_get_memory(ctx_);
    bool ok = true;
    {
        std::vector<int> cand;
        for (int ch : nodes[0].children) if (!nodes[ch].children.empty()) cand.push_back(ch);
        for (int n : pick(cand)) {
            int s = acquire_seq();
            if (s < 0) { ok = false; break; }
            llama_memory_seq_cp(mem, slot.seq, s, -1, -1);
            frontier.push_back({n, s});
        }
    }

    auto t0 = std::chrono::steady_clock::now();
    while (ok && !frontier.empty()) {
        Batch batch((int)frontier.size());
        for (auto & p : frontier) batch.add(nodes[p.node].token, ctx_len + nodes[p.node].depth - 1, p.seq, true);
        int rc = decode_batch(batch.b);
        if (st) { st->decode_calls++; st->cand_tokens += (int)frontier.size(); }
        if (rc != 0) { ok = false; break; }

        std::vector<int> cand;
        std::vector<int> parent_seq(nodes.size(), -1);
        for (size_t k = 0; k < frontier.size(); k++) {
            const Pending & p = frontier[k];
            const float * lg = llama_get_logits_ith(ctx_, (int)k);
            if (!lg) { ok = false; break; }
            float m; double lse;
            log_normalizer(lg, n_vocab_, &m, &lse);
            for (int ch : nodes[p.node].children) {
                lp[ch] = lp[p.node] + log_prob(lg, nodes[ch].token, m, lse);
                if (!nodes[ch].children.empty()) { cand.push_back(ch); parent_seq[ch] = p.seq; }
            }
        }
        if (!ok) break;
        // 下一层：先从父节点的序列复制出新序列，再归还这一层的序列
        std::vector<Pending> next;
        for (int n : pick(cand)) {
            int s = acquire_seq();
            if (s < 0) { ok = false; break; }
            llama_memory_seq_cp(mem, parent_seq[n], s, -1, -1);
            next.push_back({n, s});
        }
        if (!ok) break;
        for (auto & p : frontier) release_seq(p.seq);
        frontier.swap(next);
    }
    if (st) st->cand_ms += ms_since(t0);

    if (!ok) {
        reset();
        return false;
    }
    for (size_t i = 1; i < nodes.size(); i++)
        if (lp[i] > kNotReached)
            for (int wi : nodes[i].ends_here) (*out)[wi] = lp[i];
    return true;
}

bool SuzuModel::generate_pair(SuzuModel & a, SuzuModel & b, const TokenSeq & ctx_a, const TokenSeq & ctx_b,
                              const std::vector<TokenSeq> & words, const std::vector<Token> & to_a,
                              const std::vector<Token> & to_b, int beam, double wa, double wb, const Run2 & run2,
                              std::vector<double> * out, DecodeStats * st) {
    out->assign(words.size(), kNotReached);
    if (words.empty()) return true;
    beam = std::min({beam, a.opt_.gen_beam, b.opt_.gen_beam});
    if (beam < 1) return false;
    int sa = -1, sb = -1;
    DecodeStats sta, stb;
    run2([&] { sa = a.ensure_context(ctx_a, &sta); }, [&] { sb = b.ensure_context(ctx_b, &stb); });
    if (st) {
        st->ctx_ms += std::max(sta.ctx_ms, stb.ctx_ms);
        st->ctx_tokens += std::max(sta.ctx_tokens, stb.ctx_tokens);
        st->ctx_hit = sta.ctx_hit && stb.ctx_hit;
        st->ctx_partial = !st->ctx_hit && (sta.ctx_hit || sta.ctx_partial) && (stb.ctx_hit || stb.ctx_partial);
    }
    if (sa < 0 || sb < 0) return false;
    const int len_a = (int)ctx_a.size(), len_b = (int)ctx_b.size();
    const int max_chars = std::min({a.opt_.candidate_max_chars, a.n_ctx_train_ - len_a, b.opt_.candidate_max_chars,
                                    b.n_ctx_train_ - len_b});
    if (max_chars < 1) return false;
    auto map_tok = [](const std::vector<Token> & m, Token t) {
        return (t >= 0 && (size_t)t < m.size()) ? m[(size_t)t] : kUnkToken;
    };

    const auto tree = shared_word_tree(words, max_chars);
    const auto & nodes = tree->nodes();
    std::vector<double> la(nodes.size(), kNotReached), lb(nodes.size(), kNotReached), lp(nodes.size(), kNotReached);
    la[0] = lb[0] = lp[0] = 0;

    auto pick = [&](std::vector<int> cand) {
        size_t k = std::min(cand.size(), (size_t)beam);
        std::partial_sort(cand.begin(), cand.begin() + (long)k, cand.end(), [&](int x, int y) { return lp[x] > lp[y]; });
        cand.resize(k);
        return cand;
    };
    // 给 node 的子节点记分：每个模型用自己的 logits 与词表编号（两个模型各写各的数组，可以同时算）
    auto children_lp = [&](const SuzuModel & m, const std::vector<Token> & to, const float * lg, int node,
                           std::vector<double> & l) {
        float mx; double lse;
        log_normalizer(lg, m.n_vocab_, &mx, &lse);
        for (int ch : nodes[(size_t)node].children) l[ch] = l[node] + log_prob(lg, map_tok(to, nodes[ch].token), mx, lse);
    };
    {   // 第 1 个字：两个模型上文末位的 logits 都已在缓存里
        const ContextSlot & slot_a = a.slots_[(size_t)sa];
        const ContextSlot & slot_b = b.slots_[(size_t)sb];
        run2([&] { children_lp(a, to_a, slot_a.logits.data(), 0, la); },
             [&] { children_lp(b, to_b, slot_b.logits.data(), 0, lb); });
        for (int ch : nodes[0].children) lp[ch] = wa * la[ch] + wb * lb[ch];
    }
    struct Pending { int node; int seq_a; int seq_b; };
    std::vector<Pending> frontier;
    auto * mem_a = llama_get_memory(a.ctx_);
    auto * mem_b = llama_get_memory(b.ctx_);
    bool ok = true;
    {
        std::vector<int> cand;
        for (int ch : nodes[0].children) if (!nodes[ch].children.empty()) cand.push_back(ch);
        for (int n : pick(cand)) {
            int s1 = a.acquire_seq(), s2 = b.acquire_seq();
            if (s1 < 0 || s2 < 0) { ok = false; break; }
            llama_memory_seq_cp(mem_a, a.slots_[(size_t)sa].seq, s1, -1, -1);
            llama_memory_seq_cp(mem_b, b.slots_[(size_t)sb].seq, s2, -1, -1);
            frontier.push_back({n, s1, s2});
        }
    }

    auto t0 = std::chrono::steady_clock::now();
    while (ok && !frontier.empty()) {
        Batch ba((int)frontier.size()), bb((int)frontier.size());
        for (auto & p : frontier) {
            const PrefixNode & nd = nodes[(size_t)p.node];
            ba.add(map_tok(to_a, nd.token), len_a + nd.depth - 1, p.seq_a, true);
            bb.add(map_tok(to_b, nd.token), len_b + nd.depth - 1, p.seq_b, true);
        }
        bool ok_a = true, ok_b = true;
        auto step = [&](SuzuModel & m, Batch & batch, const std::vector<Token> & to, std::vector<double> & l, bool & good) {
            if (m.decode_batch(batch.b) != 0) { good = false; return; }
            for (size_t k = 0; k < frontier.size(); k++) {
                const float * lg = llama_get_logits_ith(m.ctx_, (int)k);
                if (!lg) { good = false; return; }
                children_lp(m, to, lg, frontier[k].node, l);
            }
        };
        run2([&] { step(a, ba, to_a, la, ok_a); }, [&] { step(b, bb, to_b, lb, ok_b); });
        if (st) { st->decode_calls++; st->cand_tokens += (int)frontier.size(); }
        if (!ok_a || !ok_b) { ok = false; break; }

        std::vector<int> cand;
        std::vector<int> parent_a(nodes.size(), -1), parent_b(nodes.size(), -1);
        for (const Pending & p : frontier) {
            for (int ch : nodes[(size_t)p.node].children) {
                lp[ch] = wa * la[ch] + wb * lb[ch];
                if (!nodes[ch].children.empty()) { cand.push_back(ch); parent_a[ch] = p.seq_a; parent_b[ch] = p.seq_b; }
            }
        }
        std::vector<Pending> next;
        for (int n : pick(cand)) {
            int s1 = a.acquire_seq(), s2 = b.acquire_seq();
            if (s1 < 0 || s2 < 0) { ok = false; break; }
            llama_memory_seq_cp(mem_a, parent_a[n], s1, -1, -1);
            llama_memory_seq_cp(mem_b, parent_b[n], s2, -1, -1);
            next.push_back({n, s1, s2});
        }
        if (!ok) break;
        for (auto & p : frontier) { a.release_seq(p.seq_a); b.release_seq(p.seq_b); }
        frontier.swap(next);
    }
    if (st) st->cand_ms += ms_since(t0);

    if (!ok) {
        a.reset();
        b.reset();
        return false;
    }
    for (size_t i = 1; i < nodes.size(); i++)
        if (lp[i] > kNotReached)
            for (int wi : nodes[i].ends_here) (*out)[wi] = lp[i];
    return true;
}

bool SuzuModel::score_generate(const TokenSeq & ctx, const std::vector<TokenSeq> & cands, const std::vector<TokenSeq> & words,
                               int beam, std::vector<double> * score_out, std::vector<double> * gen_out, DecodeStats * st) {
    beam = std::min(beam, opt_.gen_beam);
    // 共享解码依赖前缀合并；对照测量（share_prefix = false）或缺一方时，分开计算
    auto separate = [&] {
        return score(ctx, cands, score_out, st) && generate(ctx, words, beam, gen_out, st);
    };
    if (cands.empty() || words.empty() || beam < 1 || !opt_.share_prefix) return separate();
    score_out->assign(cands.size(), -1e10);
    gen_out->assign(words.size(), kNotReached);
    if ((int)cands.size() > opt_.max_candidates) return false;
    int si = ensure_context(ctx, st);
    if (si < 0) return false;
    const ContextSlot & slot = slots_[si];
    const int ctx_len = (int)ctx.size();
    const int max_chars = std::min(opt_.candidate_max_chars, n_ctx_train_ - ctx_len);
    if (max_chars < 1) return false;

    // 原生候选在前、生成词在后，建一棵树。nat：在某个原生候选的路径上；wrd：在某个生成词的路径上
    const int nc = (int)cands.size();
    std::vector<TokenSeq> all(cands);
    all.insert(all.end(), words.begin(), words.end());
    PrefixTree tree(all, max_chars, true);
    const auto & nodes = tree.nodes();
    const size_t N = nodes.size();
    std::vector<char> nat(N, 0), wrd(N, 0), nch(N, 0), wch(N, 0);
    for (size_t i = 1; i < N; i++)
        for (int ci : nodes[i].ends_here)
            for (int n = (int)i; n > 0 && !(ci < nc ? nat[n] : wrd[n]); n = nodes[n].parent) (ci < nc ? nat[n] : wrd[n]) = 1;
    for (size_t i = 1; i < N; i++) {
        int p = nodes[i].parent;
        if (nat[i]) nch[p] = 1;   // 原生打分要解码 p（单独 score 时 p 在原生树里有子节点）
        if (wrd[i]) wch[p] = 1;   // 生成可以展开 p（单独 generate 时 p 在生成树里有子节点）
    }
    std::vector<double> lp(N, kNotReached);
    std::vector<char> greach(N, 0);   // 生成可达：根的子节点，或被生成展开过的节点的子节点
    lp[0] = 0;
    {
        float m; double lse;
        log_normalizer(slot.logits.data(), n_vocab_, &m, &lse);
        for (int ch : nodes[0].children) { lp[ch] = log_prob(slot.logits.data(), nodes[ch].token, m, lse); greach[ch] = 1; }
    }
    auto pick = [&](std::vector<int> cand) {   // 与 generate 相同：取对数概率最高的 beam 个
        size_t k = std::min(cand.size(), (size_t)beam);
        std::partial_sort(cand.begin(), cand.begin() + (long)k, cand.end(), [&](int a, int b) { return lp[a] > lp[b]; });
        cand.resize(k);
        return cand;
    };

    // 每层待解码 = 原生需要的节点 ∪ 生成选中的节点；同一个节点只解码一次，输出供两路取下一字的分布
    struct Pending { int node; int seq; bool gen; };
    std::vector<Pending> frontier;
    auto * mem = llama_get_memory(ctx_);
    bool ok = true, short_of_seqs = false;
    // 按父节点分配序列：第一个子节点沿用父节点的序列，其余从父节点复制（在追加子节点之前复制）
    auto build_next = [&](const std::vector<int> & want, const std::vector<char> & is_gen, const std::vector<int> & parent_seq,
                          std::vector<Pending> * next) {
        std::vector<char> taken(N, 0);   // 按父节点下标：父序列是否已被某个子节点沿用
        for (int n : want) {
            int p = nodes[n].parent;
            int ps = parent_seq[p];
            if (!taken[p] && p != 0) { taken[p] = 1; next->push_back({n, ps, is_gen[n] != 0}); continue; }
            int s = acquire_seq();
            if (s < 0) { short_of_seqs = true; return false; }
            llama_memory_seq_cp(mem, ps, s, -1, -1);
            next->push_back({n, s, is_gen[n] != 0});
        }
        return true;
    };
    std::vector<int> parent_seq(N, -1);
    parent_seq[0] = slot.seq;
    {
        std::vector<int> gc;
        for (int ch : nodes[0].children) if (wrd[ch] && wch[ch]) gc.push_back(ch);
        std::vector<char> is_gen(N, 0);
        for (int n : pick(gc)) is_gen[n] = 1;
        std::vector<int> want;
        for (int ch : nodes[0].children) if ((nat[ch] && nch[ch]) || is_gen[ch]) want.push_back(ch);
        ok = build_next(want, is_gen, parent_seq, &frontier);
    }

    auto t0 = std::chrono::steady_clock::now();
    while (ok && !frontier.empty()) {
        Batch batch((int)frontier.size());
        for (auto & p : frontier) batch.add(nodes[p.node].token, ctx_len + nodes[p.node].depth - 1, p.seq, true);
        int rc = decode_batch(batch.b);
        if (st) { st->decode_calls++; st->cand_tokens += (int)frontier.size(); }
        if (rc != 0) { ok = false; break; }

        std::vector<int> gc, want;
        for (size_t k = 0; k < frontier.size(); k++) {
            const Pending & p = frontier[k];
            const float * lg = llama_get_logits_ith(ctx_, (int)k);
            if (!lg) { ok = false; break; }
            float m; double lse;
            log_normalizer(lg, n_vocab_, &m, &lse);
            parent_seq[p.node] = p.seq;
            for (int ch : nodes[p.node].children) {
                lp[ch] = lp[p.node] + log_prob(lg, nodes[ch].token, m, lse);
                if (p.gen) {
                    greach[ch] = 1;
                    if (wrd[ch] && wch[ch]) gc.push_back(ch);
                }
            }
        }
        if (!ok) break;
        std::vector<char> is_gen(N, 0);
        for (int n : pick(gc)) is_gen[n] = 1;
        for (auto & p : frontier)
            for (int ch : nodes[p.node].children)
                if ((nat[ch] && nch[ch]) || is_gen[ch]) want.push_back(ch);
        std::vector<Pending> next;
        ok = build_next(want, is_gen, parent_seq, &next);
        if (!ok) break;
        // 没有子节点沿用的父序列：归还
        std::vector<char> kept(N, 0);
        for (int n : want) kept[nodes[n].parent] = 1;
        for (auto & p : frontier) if (!kept[p.node]) release_seq(p.seq);
        frontier.swap(next);
    }
    if (st) st->cand_ms += ms_since(t0);

    if (!ok) {
        reset();   // 用到的序列与 KV 一并清掉
        // 序列池不够（不该发生：池按“候选上限 + 2 × 束宽”分配）：退回分开计算
        return short_of_seqs ? separate() : false;
    }
    for (size_t i = 1; i < N; i++)
        for (int ci : nodes[i].ends_here) {
            if (ci < nc) (*score_out)[ci] = lp[i];
            else if (greach[i] && lp[i] > kNotReached) (*gen_out)[ci - nc] = lp[i];
        }
    return true;
}

}  // namespace suzu
