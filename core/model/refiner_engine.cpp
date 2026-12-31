// 精排模型的原生推理引擎：复用 best_kernels() 与 Pool，实现 Refiner 接口。
#include "model/refiner.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <vector>

#include "infer/native/kernels.h"
#include "infer/native/pool.h"
#include "model/refiner_ops.h"
#include "model/refiner_ops_x86.h"
#include "model/refiner_prefix_cache.h"
#include "model/refiner_weights.h"
#ifdef SUZU_VULKAN
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "infer/vulkan/vulkan.h"
#include "model/refiner_vulkan.h"
#endif

namespace suzu {
namespace {

using Floats = std::vector<float>;
using namespace refiner_detail;

constexpr int kKeep = 32;
constexpr int kChunk = 32;
constexpr int kSlots = kHist + kTail + kBatch;
constexpr float kEps = 1e-6f;

alignas(64) constexpr float kZero768[kDim] = {};

struct RefinerSnapshot final : Refiner::Snapshot {
    const Refiner * owner = nullptr;
    Floats S;
    Floats k;
    Floats pre;
    Floats hidden;
    int hist = 0;
    long total = 0;
};

template<class Ops>
class RefinerImpl final : public Refiner {
public:
    // w 非空时与别的实例共用权重，不必 init
    explicit RefinerImpl(int n_threads, std::shared_ptr<RefinerWeights> w = {})
        : k_(nn::best_kernels()),
          threads_(std::max(1, n_threads)),
          pool_(threads_, 0),
          w_(std::move(w)) {
        if (w_) allocate();
    }
#ifdef SUZU_VULKAN
    ~RefinerImpl() override {
        gpu_cancel_ = true;
        if (gpu_thread_.joinable()) gpu_thread_.join();
        for (auto * g : {&gpu_, &gpu_ready_, &gpu_parked_, &gpu_dead_}) nn::release_in_background(std::move(*g), nullptr);
    }
#endif

    bool init(const std::string & path, std::string * err) {
        w_ = std::make_shared<RefinerWeights>();
        if (!w_->template load<Ops>(path, k_, pool_, threads_, err)) return false;
        allocate();
        return true;
    }

    int id(std::string_view ch) const override { return w_->vocab.lookup(ch); }

    void clear() override {
        cache_.clear();
        hist_ = 0;
        tail_ = 0;
        total_ = 0;
        zero_ = true;
        lost_ = false;
        std::fill(S_.begin(), S_.end(), 0.0f);
    }

    long size() const override { return total_; }
    int undoable() const override { return tail_; }

    bool rewind(int n) override {
        if (n < 0 || n > tail_) return false;
        if (n) cache_.clear();
        tail_ -= n;
        total_ -= n;
        return true;
    }

    bool score(const std::vector<int> & ids, const std::vector<std::vector<int>> & words,
               std::vector<double> * scores) override {
        if (is_aborted()) return false;
#ifdef SUZU_VULKAN
        choose_device();
#endif
        if (lost_) return false;
        for (int tok : ids) {
            if (tok < 0 || tok >= kVocab) return false;
        }
        if (scores) scores->assign(words.size(), -1e9);
        if (ids.empty() && words.empty()) return true;
        if (!words.empty() && total_ + static_cast<long>(ids.size()) == 0) return false;
        size_t p = 0;
        if (!ids.empty()) {
            if (ids.size() <= kChunk && ids.size() <= static_cast<size_t>(kTail - tail_))
                p = accept_prefix(ids);
            cache_.clear();
            if (p == ids.size() && words.empty()) return true;
        }
        while (ids.size() - p > kChunk) {
            if (is_aborted()) return false;
            size_t next_w = 0;
            if (!step(ids.data() + p, kChunk, words, 0, 0, nullptr, &next_w)) return false;
            p += kChunk;
        }
        int c = static_cast<int>(ids.size() - p);
        size_t w_idx = 0;
        do {
            if (is_aborted()) return false;
            size_t next_w = w_idx;
            if (!step(ids.data() + p, c, words, w_idx, words.size(), scores, &next_w)) return false;
            p += static_cast<size_t>(c);
            c = 0;
            w_idx = next_w;
        } while (w_idx < words.size());
        return true;
    }

    void maintain() override {
        if (tail_ > kTail - 8) fold(tail_ - kKeep);
    }

    std::unique_ptr<Snapshot> save() override {
        fold(tail_);
#ifdef SUZU_VULKAN
        if (gpu_ && !pull_memory(kHist)) lose_gpu();
#endif
        if (lost_) return nullptr;
        auto s = std::make_unique<RefinerSnapshot>();
        s->owner = this;
        s->S = S_;
        s->hist = hist_;
        s->total = total_;
        s->k.resize(static_cast<size_t>(kLayers) * kHist * kDim);
        s->pre.resize(static_cast<size_t>(kLayers) * kHist * 3 * kDim);
        for (int l = 0; l < kLayers; ++l) {
            std::memcpy(&s->k[static_cast<size_t>(l) * kHist * kDim], k_persist(l, 0),
                        static_cast<size_t>(kHist) * kDim * sizeof(float));
            std::memcpy(&s->pre[static_cast<size_t>(l) * kHist * 3 * kDim], pre_persist(l, 0),
                        static_cast<size_t>(kHist) * 3 * kDim * sizeof(float));
        }
        s->hidden.assign(&hidden_[static_cast<size_t>(kHist - 1) * kDim],
                         &hidden_[static_cast<size_t>(kHist) * kDim]);
        return s;
    }

    bool load(const Snapshot & base) override {
        const auto * s = dynamic_cast<const RefinerSnapshot *>(&base);
        if (!s || s->owner != this) return false;
        if (s->S.size() != S_.size() ||
            s->k.size() != static_cast<size_t>(kLayers) * kHist * kDim ||
            s->pre.size() != static_cast<size_t>(kLayers) * kHist * 3 * kDim ||
            s->hidden.size() != static_cast<size_t>(kDim) ||
            s->hist < 0 || s->hist > kHist || s->total < 0) {
            return false;
        }
        cache_.clear();
        S_ = s->S;
        hist_ = s->hist;
        total_ = s->total;
        tail_ = 0;
        zero_ = (total_ == 0);
        for (int l = 0; l < kLayers; ++l) {
            std::memcpy(k_persist(l, 0), &s->k[static_cast<size_t>(l) * kHist * kDim],
                        static_cast<size_t>(kHist) * kDim * sizeof(float));
            std::memcpy(pre_persist(l, 0), &s->pre[static_cast<size_t>(l) * kHist * 3 * kDim],
                        static_cast<size_t>(kHist) * 3 * kDim * sizeof(float));
        }
        std::memcpy(&hidden_[static_cast<size_t>(kHist - 1) * kDim], s->hidden.data(),
                    static_cast<size_t>(kDim) * sizeof(float));
        lost_ = false;
#ifdef SUZU_VULKAN
        if (gpu_ && !gpu_->upload(memory(), kHist)) {
            lose_gpu();
            return false;
        }
#endif
        return true;
    }

    void set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats) override {
        abort_flag_ = flag;
        beats_ = beats;
    }

#ifdef SUZU_VULKAN
    enum class GpuTest { None, Force, Swap, Fail };   // 测试用，含义见 infer/native/engine.cpp 的 SUZU_GPU

    std::string gpu_note() const override { return gpu_note_; }

    // index 小于 0：先用 CPU，后台准备显卡，实测更快才切换；之后显卡变慢就回到 CPU，过会儿再试
    bool start_gpu(int index, GpuTest test, std::string * err) {
        gpu_test_ = test;
        if (index >= 0) {
            gpu_ = new_refiner_gpu(*w_, k_.lanes, index, err);
            if (gpu_) gpu_note_ = "on: " + gpu_->device();
            return gpu_ != nullptr;
        }
        if (test == GpuTest::None) {      // 趁还没有交出去，测好 CPU 上两种批大小各要多久，其余按直线估
            cpu_small_ms_ = typical_ms(2, 15);
            cpu_large_ms_ = typical_ms(kProbeLarge / kProbeSmall + 1, 5);
            clear();
        }
        gpu_note_ = "preparing";
        gpu_thread_ = std::thread([this] {
            std::string why;
            auto gpu = new_refiner_gpu(*w_, k_.lanes, -1, &why);
            if (!gpu) {
                gpu_ready_note_ = "off: " + why;
            } else if (gpu_test_ != GpuTest::None) {
                gpu_ready_note_ = "on: " + gpu->device();
                gpu_ready_ = std::move(gpu);
            } else {
                const double g = probe_gpu(&gpu);
                if (g <= 0 || cpu_small_ms_ <= 0) {
                    gpu_ready_note_ = "off: decode failed, " + gpu->device();
                } else if (g < cpu_small_ms_ * kGpuGain) {
                    gpu_ready_note_ = gpu_text("on: ", *gpu, g, cpu_small_ms_);
                    gpu_ready_ = std::move(gpu);
                } else {
                    gpu_ready_note_ = gpu_text("off: slower than cpu, ", *gpu, g, cpu_small_ms_);
                    if (gpu->discrete()) gpu_parked_ = std::move(gpu);   // 独显可能只是正忙，过会儿再试；核显就是慢，不留
                }
            }
            nn::release_in_background(std::move(gpu), nullptr);
            gpu_done_.store(true, std::memory_order_release);
        });
        return true;
    }
#endif

private:
    void allocate() {
        const size_t b = kBatch;
        x_.resize(b * kDim);
        // 已有上文时，根节点另占一行。
        h_.resize((b + 1) * kDim);
        pr_.resize(b * kProjRows);
        att_.resize(b * kDim);
        y_.resize(b * kDim);
        gu_.resize(b * kGateUpRows);
        q_.resize(b * kFfn);
        qd_.resize(b * (kFfn / nn::kBlock));
        lb_.resize(b * (2 * kHeads));
        qq_.resize(b * kDim);
        tmp_k_.resize(b * kDim);
        tmp_r_.resize(b * kDim);
        tmp_decay_.resize(b * kHeads);

        k_mem_.resize(static_cast<size_t>(kLayers) * kPersist * kDim);
        r_mem_.resize(static_cast<size_t>(kLayers) * kPersist * kDim);
        pre_mem_.resize(static_cast<size_t>(kLayers) * kPersist * 3 * kDim);
        decay_mem_.resize(static_cast<size_t>(kLayers) * kPersist * kHeads);
        hidden_.resize(static_cast<size_t>(kSlots) * kDim);
        S_.assign(static_cast<size_t>(kLayers) * kHeads * kHead * kHead, 0.0f);
        par_.resize(kSlots);
        row_.resize(kSlots);
        edges_.reserve(kBatch * 2);
        need_.reserve(kBatch);
        ids_.reserve(kBatch);
    }

    struct Edge { int word, slot, token, depth; };
    enum class Step : uint8_t { kProj, kPre, kAtt, kOut, kGateUp, kActivate, kDown, kHidden, kHeadMul, kLse };

    bool is_aborted() const {
        return abort_flag_ && abort_flag_->load(std::memory_order_relaxed);
    }

    void tick_beat() const {
        if (beats_) beats_->fetch_add(1, std::memory_order_relaxed);
    }

    float * k_persist(int l, int slot) {
        return &k_mem_[(static_cast<size_t>(l) * kPersist + static_cast<size_t>(slot)) * kDim];
    }
    float * r_persist(int l, int slot) {
        return &r_mem_[(static_cast<size_t>(l) * kPersist + static_cast<size_t>(slot)) * kDim];
    }
    float * pre_persist(int l, int slot) {
        return &pre_mem_[(static_cast<size_t>(l) * kPersist + static_cast<size_t>(slot)) * (3 * kDim)];
    }
    float & decay_persist(int l, int slot, int h) {
        return decay_mem_[(static_cast<size_t>(l) * kPersist + static_cast<size_t>(slot)) * kHeads +
                          static_cast<size_t>(h)];
    }

    const float * k_slot(const float * k_layer, int slot) const {
        if (slot < start_) return k_layer + static_cast<size_t>(slot) * kDim;
        return &tmp_k_[static_cast<size_t>(slot - start_) * kDim];
    }
    const float * r_slot(const float * r_layer, int slot) const {
        if (slot < start_) return r_layer + static_cast<size_t>(slot) * kDim;
        return &tmp_r_[static_cast<size_t>(slot - start_) * kDim];
    }
    float decay_slot(const float * d_layer, int slot, int h) const {
        if (slot < start_) return d_layer[static_cast<size_t>(slot) * kHeads + static_cast<size_t>(h)];
        return tmp_decay_[static_cast<size_t>(slot - start_) * kHeads + static_cast<size_t>(h)];
    }

    int up(int slot) const { return slot - 1 >= kHist - hist_ ? slot - 1 : -1; }

    // 上屏文字与已经算过的路径相同时，将对应槽位移到上文末尾。
    // 父槽总在子槽之前，从前往后搬不会覆盖尚未读取的数据。
    size_t accept_prefix(const std::vector<int> & ids) {
        int parent = kHist + tail_ - 1;
        size_t used = 0;
        for (int tok : ids) {
            const int src = cache_.branches.find(parent, tok);
            if (src < 0) break;
            const int dst = kHist + tail_;
            if (src != dst) {
                for (int l = 0; l < kLayers; ++l) {
                    std::copy_n(pre_persist(l, src), 3 * kDim, pre_persist(l, dst));
                    std::copy_n(k_persist(l, src), kDim, k_persist(l, dst));
                    std::copy_n(r_persist(l, src), kDim, r_persist(l, dst));
                    std::copy_n(&decay_persist(l, src, 0), kHeads, &decay_persist(l, dst, 0));
                }
                std::copy_n(&hidden_[src * kDim], kDim, &hidden_[dst * kDim]);
            }
            parent = src;
            ++used;
            ++tail_;
            ++total_;
        }
        if (used) tick_beat();
        return used;
    }

    void fold(int n) {
        if (n <= 0 || lost_) return;
        cache_.clear();  // 折叠会改变浮点运算顺序
#ifdef SUZU_VULKAN
        if (gpu_) {
            tick_beat();
            if (!gpu_->fold(n, hist_, zero_, beats_)) return lose_gpu();
            hist_ = std::min(kHist, hist_ + n);
            tail_ -= n;
            zero_ = false;
            return;
        }
#endif
        struct FoldJob final : nn::Job {
            RefinerImpl & s;
            int n;
            FoldJob(RefinerImpl & a, int b) : s(a), n(b) {
                chunks_.push_back(kLayers * kHeads);
                start();
            }
            bool enter(uint32_t) override {
                s.tick_beat();
                return true;
            }
            void run_chunk(uint32_t, uint32_t c) override {
                const int l = static_cast<int>(c) / kHeads;
                const int h = static_cast<int>(c) % kHeads;
                float * S = &s.S_[static_cast<size_t>(c) * kHead * kHead];
                for (int i = 0; i < n; ++i) {
                    const int slot = kHist + i;
                    const int p = s.up(slot);
                    if (p < 0) continue;
                    const float g = s.decay_persist(l, slot, h);
                    const float * k = s.k_persist(l, p) + h * kHead;
                    const float * r = s.r_persist(l, slot) + h * kHead;
                    Ops::fold_rank1(S, k, r, g);
                }
            }
        } job(*this, n);
        job.enter(0);
        pool_.run(job, threads_);

        const int keep = tail_ - n;
        for (int l = 0; l < kLayers; ++l) {
            std::memmove(k_persist(l, 0), k_persist(l, n), static_cast<size_t>(kHist + keep) * kDim * sizeof(float));
            std::memmove(r_persist(l, 0), r_persist(l, n), static_cast<size_t>(kHist + keep) * kDim * sizeof(float));
            std::memmove(pre_persist(l, 0), pre_persist(l, n),
                         static_cast<size_t>(kHist + keep) * 3 * kDim * sizeof(float));
            std::memmove(&decay_persist(l, 0, 0), &decay_persist(l, n, 0),
                         static_cast<size_t>(kHist + keep) * kHeads * sizeof(float));
        }
        std::memmove(&hidden_[0], &hidden_[static_cast<size_t>(n) * kDim],
                     static_cast<size_t>(kHist + keep) * kDim * sizeof(float));
        hist_ = std::min(kHist, hist_ + n);
        tail_ = keep;
        zero_ = false;
    }

    void persist_row(int l, int i) {
        const int dst = start_ + i;
        std::copy_n(&pr_[i * kProjRows], 3 * kDim, pre_persist(l, dst));
        std::copy_n(&tmp_k_[i * kDim], kDim, k_persist(l, dst));
        std::copy_n(&tmp_r_[i * kDim], kDim, r_persist(l, dst));
        std::copy_n(&tmp_decay_[i * kHeads], kHeads, &decay_persist(l, dst, 0));
    }

    bool step(const int * ids, int c, const std::vector<std::vector<int>> & words,
              size_t w, size_t end, std::vector<double> * out, size_t * next_w) {
        if (tail_ + c > kTail) {
            if (is_aborted()) return false;
            fold(tail_ - kKeep);
            if (lost_) return false;
        }
        const int root = kHist + tail_ + c - 1;
        auto & branches = cache_.branches;
        branches.prepare(root, words, w, end);
        const int held = branches.size();
        start_ = kHist + tail_ + held;
        ids_.assign(ids, ids + c);
        for (int s = 0; s <= root; ++s) par_[s] = up(s);
        edges_.clear();
        for (; w < end; ++w) {
            const auto & t = words[w];
            if (t.empty() || std::any_of(t.begin(), t.end(), [](int x) { return x < 4 || x >= kVocab; })) {
                continue;
            }
            double sum = 0;
            const size_t hit = out ? cache_.lookup(t, sum) : 0;
            if (hit == t.size()) {
                (*out)[w] = sum;
                continue;
            }
            if (t.size() - 1 > static_cast<size_t>(kBatch - c - branches.size())) {
                if (c == 0 && ids_.empty()) continue;
                break;
            }
            if (out) (*out)[w] = sum;
            int p = root;
            for (size_t j = 0; j < t.size(); ++j) {
                if (j >= hit) edges_.push_back({static_cast<int>(w), p, t[j], static_cast<int>(j)});
                if (j + 1 == t.size()) break;
                p = branches.child(p, t[j], start_, ids_, par_);
            }
        }
        *next_w = w;

        n_ = static_cast<int>(ids_.size());
        persist_n_ = c;
        need_.clear();
        std::fill(row_.begin(), row_.end(), -1);
        for (const auto & e : edges_) {
            if (row_[e.slot] < 0) {
                row_[e.slot] = static_cast<int>(need_.size());
                need_.push_back(e.slot);
            }
        }
        peaks_.resize(need_.size());
        lses_.resize(need_.size());
        if (!n_ && need_.empty()) {
            tick_beat();
            return true;
        }
#ifdef SUZU_VULKAN
        if (gpu_) {
            branches.clear();
            if (!step_gpu()) return false;
            finish(c, words, out, gpu_->logits());
            return true;
        }
#endif
        persist_n_ += branches.retain(held, kTail - tail_ - c);
        const size_t need_logits = need_.size() * static_cast<size_t>(kVocab);
        if (need_logits > logits_.size()) logits_.resize(need_logits);

        for (int i = 0; i < n_; ++i) {
            const nn::Q8Block * emb_row = w_->emb_raw + static_cast<size_t>(ids_[i]) * (kDim / nn::kBlock);
            k_.embed(emb_row, kZero768, kDim, &x_[static_cast<size_t>(i) * kDim]);
        }

        if (n_ > 0 || !need_.empty()) {
            Run job(*this);
            if (!job.go()) {
                branches.clear();
                return false;
            }
        }

        finish(c, words, out, logits_.data());
        return true;
    }

    void finish(int c, const std::vector<std::vector<int>> & words, std::vector<double> * out, const float * logits) {
        tail_ += c;
        total_ += c;
        if (out) {
            int next_row = 0;
            for (const auto & e : edges_) {
                const int r = row_[e.slot];
                // 行号按首次出现分配，共享前缀只复制一次。
                if (r == next_row) {
                    ++next_row;
                    cache_.save(words[e.word], e.depth, (*out)[e.word],
                                logits + static_cast<size_t>(r) * kVocab, peaks_[r], lses_[r]);
                }
                (*out)[e.word] += static_cast<double>(logits[static_cast<size_t>(r) * kVocab + e.token])
                                - static_cast<double>(peaks_[r]) - lses_[r];
            }
        }
    }

#ifdef SUZU_VULKAN
    static constexpr int kProbeSmall = 8, kProbeLarge = 32, kWatch = 12;
    static constexpr double kGpuGain = 0.9, kGpuReturn = 0.7, kGpuSlow = 1.0;   // 显卡与 CPU 用时之比：首次启用、停用后重新启用、停用
    static constexpr double kRetryMinMs = 10'000, kRetryMaxMs = 60'000;

    static double now_ms() {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    static std::string gpu_text(const char * state, const RefinerGpu & gpu, double g, double c) {
        char ms[64];
        std::snprintf(ms, sizeof ms, " (gpu %.2f ms, cpu %.2f ms)", g, c);
        return state + gpu.device() + ms;
    }

    RefinerGpu::Memory memory() {
        return {k_mem_.data(), r_mem_.data(), pre_mem_.data(), decay_mem_.data(), hidden_.data(), S_.data()};
    }

    bool pull_memory(int slots) {
        if (!gpu_->download(memory(), slots)) return false;
        if (zero_) std::fill(S_.begin(), S_.end(), 0.0f);   // 清空时显存里的累计没有动
        return true;
    }

    // 24 字上文后接 8 个 len 字候选的耗时中位数，每次要算 8 × (len - 1) 行。失败返回负数。记忆会被改动
    double typical_ms(int len, int runs) {
        clear();
        std::vector<int> ctx{kStart};
        for (int i = 0; i < 24; ++i) ctx.push_back(4 + i);
        std::vector<std::vector<int>> words(kProbeSmall);
        for (int i = 0; i < kProbeSmall; ++i)
            for (int j = 0; j < len; ++j) words[static_cast<size_t>(i)].push_back(40 + i * 16 + j);
        if (!score(ctx, {}, nullptr)) return -1;
        std::vector<double> ms, z;
        for (int t = 0; t < runs / 2 + runs; ++t) {
            if (gpu_cancel_) return -1;
            cache_.clear();  // 探测设备速度时必须真的计算
            const double t0 = now_ms();
            if (!score({}, words, &z)) return -1;
            if (t >= runs / 2) ms.push_back(now_ms() - t0);
        }
        std::nth_element(ms.begin(), ms.begin() + runs / 2, ms.end());
        return ms[static_cast<size_t>(runs / 2)];
    }

    // 后台线程上测：另开一个实例，不碰正在用的记忆
    double probe_gpu(std::unique_ptr<RefinerGpu> * gpu) {
        RefinerImpl probe(1, w_);
        probe.gpu_test_ = GpuTest::Force;
        probe.gpu_ = std::move(*gpu);
        const double ms = gpu_cancel_ ? -1 : probe.typical_ms(2, 15);
        *gpu = std::move(probe.gpu_ ? probe.gpu_ : probe.gpu_dead_);
        return ms;
    }

    // 停用着的显卡再测一次，够快就准备切回去
    void retry_gpu() {
        gpu_thread_ = std::thread([this] {
            const double g = probe_gpu(&gpu_parked_);
            if (g <= 0) {
                gpu_ready_note_ = "off: " + gpu_parked_->device() + " failed";
                nn::release_in_background(std::move(gpu_parked_), nullptr);
            } else if (g < cpu_small_ms_ * kGpuReturn) {
                gpu_ready_note_ = gpu_text("on: ", *gpu_parked_, g, cpu_small_ms_);
                gpu_ready_ = std::move(gpu_parked_);
            }
            gpu_done_.store(true, std::memory_order_release);
        });
    }

    // 每次打分之前：接手后台的结果，决定这次在哪边算
    void choose_device() {
        if (gpu_done_.load(std::memory_order_acquire)) {
            gpu_done_ = false;
            gpu_thread_.join();
            if (!gpu_ready_note_.empty()) gpu_note_ = std::move(gpu_ready_note_);
            gpu_ready_note_.clear();
            if (gpu_ready_) enter_gpu(std::move(gpu_ready_));
            else if (gpu_parked_) park_gpu(std::move(gpu_parked_));
        }
        if (gpu_test_ == GpuTest::Swap && (gpu_ || gpu_parked_) && ++swap_count_ % 3 == 0) {
            if (!gpu_) return enter_gpu(std::move(gpu_parked_));
            gpu_slow_ = true;
        }
        if (gpu_ && gpu_slow_) {
            if (!pull_memory(kHist + tail_)) return lose_gpu();
            if (now_ms() - gpu_since_ms_ > kRetryMaxMs) retry_wait_ms_ = kRetryMinMs;   // 稳定用过一阵，重新从短间隔试起
            gpu_note_ = gpu_text("paused: busy, ", *gpu_, gpu_ms_ / kWatch, cpu_ms_ / kWatch);
            park_gpu(std::move(gpu_));
        }
        if (gpu_parked_ && !gpu_thread_.joinable() && gpu_test_ == GpuTest::None && now_ms() >= retry_at_ms_) retry_gpu();
    }

    void enter_gpu(std::unique_ptr<RefinerGpu> gpu) {
        cache_.branches.clear();
        if (lost_ || !gpu->upload(memory(), kHist + tail_)) {
            gpu_note_ = "off: cannot copy memory";
            gpu_dead_ = std::move(gpu);
            return;
        }
        gpu_ = std::move(gpu);
        gpu_since_ms_ = now_ms();
        gpu_slow_ = false;
        watched_ = 0;
        gpu_ms_ = cpu_ms_ = 0;
    }

    void park_gpu(std::unique_ptr<RefinerGpu> gpu) {
        gpu_parked_ = std::move(gpu);
        retry_at_ms_ = now_ms() + retry_wait_ms_;
        retry_wait_ms_ = std::min(retry_wait_ms_ * 2, kRetryMaxMs);
    }

    // 显卡出错：记忆在显存里，跟着丢了。上层收到失败后会清空重来，之后在 CPU 上算
    void lose_gpu() {
        gpu_note_ = "off: " + gpu_->device() + " failed";
        gpu_dead_ = std::move(gpu_);             // 释放要几百毫秒，留到销毁时
        lost_ = true;
    }

    bool step_gpu() {
        tick_beat();
        if (is_aborted()) return false;
        if (n_ == 0 && need_.empty()) return true;
        const RefinerGpu::Rows rows{start_, persist_n_, n_, ids_.data(), par_.data(), need_.data(), static_cast<int>(need_.size()), zero_};
        const double t0 = now_ms();
        if ((gpu_test_ == GpuTest::Fail && ++fail_count_ == 3) || !gpu_->step(rows, beats_)) {
            lose_gpu();
            return false;
        }
        for (size_t i = 0; i < need_.size(); ++i)
            k_.normalizer(gpu_->logits() + i * kVocab, kVocab, &peaks_[i], &lses_[i]);
        watch_gpu(now_ms() - t0);
        return true;
    }

    // 每 kWatch 次结一次账：显卡用时超过 CPU 的估计就停用。单次封顶，免得一次卡顿就切换
    void watch_gpu(double ms) {
        if (gpu_test_ != GpuTest::None || n_ == 0) return;
        const double per = std::max(0.0, (cpu_large_ms_ - cpu_small_ms_) / (kProbeLarge - kProbeSmall));
        const double cpu = std::max(cpu_small_ms_ * 0.5, cpu_small_ms_ + per * (n_ - kProbeSmall));
        gpu_ms_ += std::min(ms, cpu * 4);
        cpu_ms_ += cpu;
        if (++watched_ < kWatch) return;
        if (gpu_ms_ > cpu_ms_ * kGpuSlow) { gpu_slow_ = true; return; }
        watched_ = 0;
        gpu_ms_ = cpu_ms_ = 0;
    }

    std::unique_ptr<RefinerGpu> gpu_;            // 非空时在显卡上算，CPU 一侧的记忆不再更新
    std::unique_ptr<RefinerGpu> gpu_dead_;       // 出过错的，不再用
    std::unique_ptr<RefinerGpu> gpu_ready_;      // 后台线程准备好的，gpu_done_ 之后才能碰
    std::unique_ptr<RefinerGpu> gpu_parked_;     // 太慢而停用的，重测时归后台线程
    std::string gpu_ready_note_, gpu_note_;
    GpuTest gpu_test_ = GpuTest::None;
    int swap_count_ = 0, fail_count_ = 0, watched_ = 0;
    double cpu_small_ms_ = 0, cpu_large_ms_ = 0;
    bool gpu_slow_ = false;
    double gpu_ms_ = 0, cpu_ms_ = 0;             // 最近 watched_ 次：显卡实际用时、CPU 的估计
    double gpu_since_ms_ = 0, retry_at_ms_ = 0, retry_wait_ms_ = kRetryMinMs;
    std::atomic<bool> gpu_done_{false}, gpu_cancel_{false};
    std::thread gpu_thread_;
#endif

    struct Run final : nn::Job {
        RefinerImpl & s;
        struct PlanItem { Step step; int layer; int per; };
        std::vector<PlanItem> plan;

        explicit Run(RefinerImpl & self) : s(self) {
            plan.reserve(kLayers * 7 + 3);
            chunks_.reserve(kLayers * 7 + 3);
            auto add = [&](Step st, int l, int units, int per) {
                plan.push_back({st, l, per});
                chunks_.push_back(static_cast<uint32_t>((units + per - 1) / per));
            };
            const int per_32 = std::max(1, 32 / s.k_.lanes);
            const int per_64 = std::max(1, 64 / s.k_.lanes);
            if (s.n_ > 0) {
                for (int l = 0; l < kLayers; ++l) {
                    const LayerWeights & L = s.w_->layers[l];
                    add(Step::kProj, l, L.proj.groups, per_32);
                    add(Step::kPre, l, s.n_, 1);
                    add(Step::kAtt, l, kHeads, 1);
                    add(Step::kOut, l, L.o.groups, per_32);
                    add(Step::kGateUp, l, L.gate_up.groups, per_32);
                    add(Step::kActivate, l, s.n_, 1);
                    add(Step::kDown, l, L.down.groups, per_32);
                }
                add(Step::kHidden, 0, 1, 1);
            }
            if (!s.need_.empty()) {
                add(Step::kHeadMul, 0, s.w_->head.groups, per_64);
                add(Step::kLse, 0, static_cast<int>(s.need_.size()), 1);
            }
            start();
        }

        bool go() {
            if (!enter(0)) return false;
            s.pool_.run(*this, s.threads_);
            return !aborted();
        }

        void quant(const float * x, int dim, int n) {
            const int blocks = dim / nn::kBlock;
            for (int i = 0; i < n; ++i) {
                s.k_.quantize(x + static_cast<size_t>(i) * dim, blocks,
                              &s.q_[static_cast<size_t>(i) * dim],
                              &s.qd_[static_cast<size_t>(i) * blocks]);
            }
        }

        void residual() {
            for (int i = 0; i < s.n_; ++i) {
                s.k_.add(&s.x_[static_cast<size_t>(i) * kDim], &s.y_[static_cast<size_t>(i) * kDim], kDim);
            }
        }

        void normed(const float * w) {
            for (int i = 0; i < s.n_; ++i) {
                Ops::rms_norm(&s.x_[static_cast<size_t>(i) * kDim], w, kDim, kEps,
                              &s.h_[static_cast<size_t>(i) * kDim]);
            }
            quant(s.h_.data(), kDim, s.n_);
        }

        bool enter(uint32_t phase) override {
            s.tick_beat();
            if (s.is_aborted()) return false;
            const PlanItem item = plan[phase];
            const LayerWeights & L = s.w_->layers[item.layer];
            switch (item.step) {
                case Step::kProj:
                    if (item.layer > 0) residual();
                    normed(L.norm1);
                    break;
                case Step::kPre:
                case Step::kAtt:
                    break;
                case Step::kOut:
                    quant(s.att_.data(), kDim, s.n_);
                    break;
                case Step::kGateUp:
                    residual();
                    normed(L.norm2);
                    break;
                case Step::kActivate:
                case Step::kDown:
                    break;
                case Step::kHidden:
                    residual();
                    break;
                case Step::kHeadMul:
                    for (size_t i = 0; i < s.need_.size(); ++i) {
                        Ops::rms_norm(&s.hidden_[static_cast<size_t>(s.need_[i]) * kDim],
                                      s.w_->norm, kDim, kEps, &s.h_[i * kDim]);
                    }
                    quant(s.h_.data(), kDim, static_cast<int>(s.need_.size()));
                    break;
                case Step::kLse:
                    break;
            }
            return true;
        }

        void mul(const PackedMatrix & m, uint32_t chunk, int per, int n_rows, float * out) {
            const int g0 = static_cast<int>(chunk) * per;
            const int g1 = std::min(m.groups, g0 + per);
            const int lanes = s.k_.lanes;
            for (int g = g0; g < g1; ++g) {
                const void * grp = m.group(g);
                float * o = out + g * lanes;
                const uint8_t * qp = s.q_.data();
                const float * dp = s.qd_.data();
                int rem = n_rows;
                while (rem > 0) {
                    const int step_rows = std::min(rem, nn::kMaxTile);
                    s.k_.matmul(grp, m.blocks, qp, dp, step_rows, nullptr, o, m.rows);
                    rem -= step_rows;
                    qp += static_cast<size_t>(step_rows) * m.blocks * nn::kBlock;
                    dp += static_cast<size_t>(step_rows) * m.blocks;
                    o += static_cast<size_t>(step_rows) * m.rows;
                }
            }
        }

        void run_chunk(uint32_t phase, uint32_t c) override {
            const PlanItem item = plan[phase];
            const LayerWeights & L = s.w_->layers[item.layer];
            switch (item.step) {
                case Step::kProj:
                    mul(L.proj, c, item.per, s.n_, s.pr_.data());
                    break;
                case Step::kPre:
                    s.conv(item.layer, static_cast<int>(c));
                    break;
                case Step::kAtt:
                    s.attend(item.layer, static_cast<int>(c));
                    break;
                case Step::kOut:
                    mul(L.o, c, item.per, s.n_, s.y_.data());
                    break;
                case Step::kGateUp:
                    mul(L.gate_up, c, item.per, s.n_, s.gu_.data());
                    break;
                case Step::kActivate: {
                    // 这里各行已经独立，顺便并行写回，避免在阶段切换时串行复制。
                    if (static_cast<int>(c) < s.persist_n_) s.persist_row(item.layer, static_cast<int>(c));
                    const float * g = &s.gu_[static_cast<size_t>(c) * kGateUpRows];
                    alignas(64) float mid[kFfn];
                    Ops::silu_mul(g, g + kFfn, kFfn, mid);
                    constexpr int blocks = kFfn / nn::kBlock;
                    s.k_.quantize(mid, blocks, &s.q_[c * kFfn], &s.qd_[c * blocks]);
                    break;
                }
                case Step::kDown:
                    mul(L.down, c, item.per, s.n_, s.y_.data());
                    break;
                case Step::kHidden:
                    std::memcpy(&s.hidden_[static_cast<size_t>(s.start_) * kDim], s.x_.data(),
                                static_cast<size_t>(s.n_) * kDim * sizeof(float));
                    break;
                case Step::kHeadMul:
                    mul(s.w_->head, c, item.per, static_cast<int>(s.need_.size()), s.logits_.data());
                    break;
                case Step::kLse:
                    s.k_.normalizer(&s.logits_[static_cast<size_t>(c) * kVocab], kVocab,
                                    &s.peaks_[c], &s.lses_[c]);
                    break;
            }
        }
    };

    void conv(int l, int i) {
        const LayerWeights & L = w_->layers[l];
        const int slot = start_ + i;
        float * dst[3] = {
            &qq_[static_cast<size_t>(i) * kDim],
            &tmp_k_[static_cast<size_t>(i) * kDim],
            &tmp_r_[static_cast<size_t>(i) * kDim],
        };
        int anc[4];
        int taps = 0;
        for (int j = slot; j >= 0 && taps < 4; j = par_[j]) anc[taps++] = j;
        for (int z = 0; z < 3; ++z) {
            const float * src[4];
            const float * w[4];
            for (int a = 0; a < taps; ++a) {
                if (anc[a] < start_) {
                    src[a] = pre_persist(l, anc[a]) + z * kDim;
                } else {
                    src[a] = &pr_[static_cast<size_t>(anc[a] - start_) * kProjRows + z * kDim];
                }
                w[a] = L.conv_w[z] + (3 - a) * kDim;
            }
            Ops::conv_silu(src, w, taps, L.conv_b[z], kDim, dst[z]);
            if (z != 2) {
                for (int h = 0; h < kDim; h += kHead) {
                    Ops::rms_norm(dst[z] + h, nullptr, kHead, kEps, dst[z] + h);
                }
            }
        }
        const float * x = &h_[static_cast<size_t>(i) * kDim];
        for (int h = 0; h < kHeads; ++h) {
            lb_[static_cast<size_t>(i) * (2 * kHeads) + h] =
                Ops::dot(x, L.lam_w + h * kDim, kDim) + L.lam_b[h];
            lb_[static_cast<size_t>(i) * (2 * kHeads) + kHeads + h] =
                Ops::dot(x, L.beta_w + h * kDim, kDim) + L.beta_b[h];
        }
    }

    void attend(int l, int h) {
        const LayerWeights & L = w_->layers[l];
        const int hh = h * kHead;
        const float * S = &S_[(static_cast<size_t>(l) * kHeads + static_cast<size_t>(h)) * kHead * kHead];
        const float * k_layer = &k_mem_[static_cast<size_t>(l) * kPersist * kDim];
        const float * r_layer = &r_mem_[static_cast<size_t>(l) * kPersist * kDim];
        const float * d_layer = &decay_mem_[static_cast<size_t>(l) * kPersist * kHeads];
        for (int i = 0; i < n_; ++i) {
            const int slot = start_ + i;
            const int p = par_[slot];
            float * r = &tmp_r_[static_cast<size_t>(i) * kDim + hh];
            float * o = &att_[static_cast<size_t>(i) * kDim + hh];
            float & decay = tmp_decay_[static_cast<size_t>(i) * kHeads + static_cast<size_t>(h)];
            std::memset(o, 0, static_cast<size_t>(kHead) * sizeof(float));
            if (p < 0) {
                std::memset(r, 0, static_cast<size_t>(kHead) * sizeof(float));
                decay = 1.0f;
                continue;
            }
            const float * k = k_slot(k_layer, p) + hh;
            const float * q = &qq_[static_cast<size_t>(i) * kDim + hh];
            const float en = Ops::dot(k, k, kHead);
            const float lam = refiner_ops::sigmoid_scalar(lb_[static_cast<size_t>(i) * (2 * kHeads) + h]) * en;
            const float eta = en > 0.0f
                ? 2.0f * refiner_ops::sigmoid_scalar(lb_[static_cast<size_t>(i) * (2 * kHeads) + kHeads + h]) /
                      (en + lam + 1e-5f)
                : 0.0f;
            decay = 1.0f - std::min(0.9999f, eta * lam);
            for (int d = 0; d < kHead; ++d) r[d] *= eta;
            float scale = 1.0f;
            for (int j = p; j >= kHist; j = par_[j]) {
                const int pj = par_[j];
                if (pj < 0) break;
                const float * key = k_slot(k_layer, pj) + hh;
                const float * prev = r_slot(r_layer, j) + hh;
                Ops::axpy(r, prev, -eta * scale * Ops::dot(k, key, kHead), kHead);
                Ops::axpy(o, prev, decay * scale * Ops::dot(q, key, kHead), kHead);
                scale *= decay_slot(d_layer, j, h);
            }
            if (!zero_) {
                Ops::readout_pair(r, o, S, k, q, -eta * scale, decay * scale);
            }
            Ops::axpy(o, r, Ops::dot(q, k, kHead), kHead);
            Ops::rms_norm(o, L.out_norm, kHead, kEps, o);
            const float * g = &pr_[static_cast<size_t>(i) * kProjRows + 3 * kDim + hh];
            Ops::mul_silu_inplace(o, g, kHead);
        }
    }

    const nn::Kernels & k_;
    int threads_ = 1;
    nn::Pool pool_;
    std::shared_ptr<RefinerWeights> w_;

    int start_ = 0;
    int persist_n_ = 0;  // 上文行，加上 CPU 会暂存的候选行
    int n_ = 0;
    int hist_ = 0;
    int tail_ = 0;
    long total_ = 0;
    bool zero_ = true;
    bool lost_ = false;                          // 记忆丢了，clear() 或 load() 之前不能打分

    const std::atomic<bool> * abort_flag_ = nullptr;
    std::atomic<uint64_t> * beats_ = nullptr;

    std::vector<int> ids_, par_, row_, need_;
    std::vector<Edge> edges_;
    RefinerPrefixCache cache_;
    std::vector<uint8_t> q_;
    Floats x_, h_, pr_, att_, y_, gu_, qd_, lb_, qq_;
    Floats tmp_k_, tmp_r_, tmp_decay_;
    Floats k_mem_, r_mem_, pre_mem_, decay_mem_, hidden_, S_, logits_, peaks_;
    std::vector<double> lses_;
};

template<class Ops>
std::unique_ptr<Refiner> make_refiner(const std::string & path, int n_threads, bool gpu, std::string * err) {
    auto impl = std::make_unique<RefinerImpl<Ops>>(n_threads);
    if (!impl->init(path, err)) return nullptr;
#ifdef SUZU_VULKAN
    using T = typename RefinerImpl<Ops>::GpuTest;
    if (const char * test = std::getenv("SUZU_GPU")) {
        const bool late = !std::strcmp(test, "late"), swap = !std::strcmp(test, "swap"), fail = !std::strcmp(test, "fail");
        if (!impl->start_gpu(late || swap ? -1 : std::atoi(test), swap ? T::Swap : fail ? T::Fail : T::Force, err)) return nullptr;
    } else if (gpu) {
        impl->start_gpu(-1, T::None, nullptr);
    }
#else
    (void)gpu;
#endif
    return impl;
}

}  // namespace

std::unique_ptr<Refiner> load_refiner(const std::string & path, int n_threads, bool gpu, std::string * err) {
    try {
#if SUZU_REFINER_HAS_NEON
        if (refiner_ops::use_neon_aux(nn::best_kernels())) return make_refiner<refiner_ops::NeonOps>(path, n_threads, gpu, err);
#elif SUZU_REFINER_HAS_AVX2
        if (refiner_ops::use_avx2_aux(nn::best_kernels())) return make_refiner<refiner_ops::Avx2Ops>(path, n_threads, gpu, err);
#endif
        return make_refiner<refiner_ops::ScalarOps>(path, n_threads, gpu, err);
    } catch (const std::bad_alloc &) {
        if (err) *err = "out of memory";
        return nullptr;
    }
}

}  // namespace suzu
