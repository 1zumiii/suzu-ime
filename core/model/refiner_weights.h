// 精排模型的权重加载、展开、重排与只读映射缓存（R8Cache / 堆回退）。
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <vector>

#include "infer/native/kernels.h"
#include "infer/native/pool.h"
#include "infer/native/suzuw.h"
#include "infer/r8_cache.h"
#include "model/refiner.h"
#include "model/refiner_ops.h"

namespace suzu::refiner_detail {

constexpr int kDim = 768;
constexpr int kHeads = 12;
constexpr int kHead = 64;
constexpr int kFfn = 2048;
constexpr int kLayers = 12;
constexpr int kVocab = 8192;
constexpr int kProjRows = 3072;
constexpr int kGateUpRows = 4096;

constexpr int kHist = 3;        // 折叠之后还要留的格数
constexpr int kTail = 64;       // 还没折叠的格数上限
constexpr int kPersist = kHist + kTail;
constexpr int kBatch = 96;      // 一次最多算的行数

constexpr size_t kAlign = 64;
constexpr size_t align_up(size_t n) { return (n + kAlign - 1) & ~(kAlign - 1); }

struct CacheKey {
    uint8_t sha256[32];
    uint32_t part;
};

struct PackedMatrix {
    const char * data = nullptr;
    int rows = 0;
    int cols = 0;
    int groups = 0;
    int blocks = 0;
    size_t group_bytes = 0;
    const void * group(int g) const { return data + static_cast<size_t>(g) * group_bytes; }
};

struct LayerWeights {
    const float * norm1 = nullptr;
    const float * norm2 = nullptr;
    const float * out_norm = nullptr;
    const float * conv_w[3] = {nullptr, nullptr, nullptr};
    const float * conv_b[3] = {nullptr, nullptr, nullptr};
    const float * beta_w = nullptr;
    const float * beta_b = nullptr;
    const float * lam_w = nullptr;
    const float * lam_b = nullptr;
    PackedMatrix proj, o, gate_up, down;
};

struct VocabEntry {
    uint32_t off;
    uint16_t len;
    uint16_t id;
};

class CompactVocab {
public:
    void build(const nn::Suzuw & w) {
        size_t total = 0;
        for (uint32_t i = 0; i < w.vocab_size(); ++i) total += w.token(i).size();
        blob_.reserve(total);
        entries_.reserve(w.vocab_size());
        for (uint32_t i = 0; i < w.vocab_size(); ++i) {
            const std::string_view sv = w.token(i);
            const uint32_t off = static_cast<uint32_t>(blob_.size());
            blob_.insert(blob_.end(), sv.begin(), sv.end());
            entries_.push_back({off, static_cast<uint16_t>(sv.size()), static_cast<uint16_t>(i)});
        }
        std::sort(entries_.begin(), entries_.end(), [this](const VocabEntry & a, const VocabEntry & b) {
            return view(a) < view(b);
        });
    }

    int lookup(std::string_view ch) const {
        if (ch.empty() || entries_.empty()) return Refiner::kUnknown;
        size_t lo = 0, hi = entries_.size();
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            const int cmp = view(entries_[mid]).compare(ch);
            if (cmp < 0) lo = mid + 1;
            else if (cmp > 0) hi = mid;
            else return entries_[mid].id;
        }
        return Refiner::kUnknown;
    }

private:
    std::string_view view(const VocabEntry & e) const {
        return std::string_view(blob_.data() + e.off, e.len);
    }

    std::vector<char> blob_;
    std::vector<VocabEntry> entries_;
};

struct MatrixSpec {
    uint32_t base_tid;
    int rows;
    int cols;
    size_t offset;
};

template<class Ops>
struct UnpackLayerJob final : nn::Job {
    const nn::Suzuw & src;
    const nn::Kernels & k;
    const MatrixSpec * specs;
    int count;
    char * dst;
    std::vector<std::vector<float>> g1_t;
    std::vector<std::vector<float>> g2;
    std::vector<float> beta;
    struct Task { int spec_idx; int group; };
    std::vector<Task> tasks;

    UnpackLayerJob(const nn::Suzuw & s, const nn::Kernels & kn,
                   const MatrixSpec * sp, int cnt, char * out)
        : src(s), k(kn), specs(sp), count(cnt), dst(out),
          g1_t(static_cast<size_t>(cnt)), g2(static_cast<size_t>(cnt)), beta(static_cast<size_t>(cnt), 1.0f) {
        std::vector<float> g1(256 * 8);
        for (int i = 0; i < cnt; ++i) {
            nn::Suzuw::decode_to_f32(*src.tensor(specs[i].base_tid + 1), g1.data(), g1.size(), nullptr);
            g1_t[i].resize(8 * 256);
            for (int h = 0; h < 256; ++h)
                for (int q = 0; q < 8; ++q) g1_t[i][q * 256 + h] = g1[h * 8 + q];
            g2[i].resize(16 * 256);
            nn::Suzuw::decode_to_f32(*src.tensor(specs[i].base_tid + 2), g2[i].data(), g2[i].size(), nullptr);
            nn::Suzuw::decode_to_f32(*src.tensor(specs[i].base_tid + 3), &beta[i], 1, nullptr);
            const int groups = specs[i].rows / k.lanes;
            for (int g = 0; g < groups; ++g) tasks.push_back({i, g});
        }
        chunks_.push_back(static_cast<uint32_t>(tasks.size()));
        start();
    }

    bool enter(uint32_t) override { return true; }

    void run_chunk(uint32_t, uint32_t c) override {
        const Task t = tasks[c];
        const MatrixSpec & sp = specs[t.spec_idx];
        const auto & codes = *src.tensor(sp.base_tid);
        const int lanes = k.lanes;
        const int blocks = sp.cols / nn::kBlock;
        const int tile_rows = lanes / 4;
        std::vector<float> rows_buf(static_cast<size_t>(lanes) * sp.cols);
        for (int tr = 0; tr < tile_rows; ++tr) {
            refiner_ops::expand_block_4rows<Ops>(codes, g1_t[t.spec_idx].data(), g2[t.spec_idx].data(),
                                                 beta[t.spec_idx], t.group * tile_rows + tr, sp.cols,
                                                 rows_buf.data() + static_cast<size_t>(tr) * 4 * sp.cols);
        }
        std::vector<nn::Q8Block> qbuf(static_cast<size_t>(lanes) * blocks);
        std::vector<const nn::Q8Block *> ptrs(static_cast<size_t>(lanes));
        for (int i = 0; i < lanes; ++i) {
            nn::Q8Block * row_q = qbuf.data() + static_cast<size_t>(i) * blocks;
            refiner_ops::quantize_row_q8(rows_buf.data() + static_cast<size_t>(i) * sp.cols, sp.cols, row_q);
            ptrs[static_cast<size_t>(i)] = row_q;
        }
        char * out_grp = dst + sp.offset + static_cast<size_t>(t.group) * blocks * k.block_bytes;
        k.pack(ptrs.data(), blocks, out_grp);
    }
};

struct UnpackEmbJob final : nn::Job {
    const nn::Suzuw::TensorView & emb;
    const nn::Kernels & k;
    nn::Q8Block * raw_dst;
    char * head_dst;

    UnpackEmbJob(const nn::Suzuw::TensorView & e, const nn::Kernels & kn, nn::Q8Block * raw, char * head)
        : emb(e), k(kn), raw_dst(raw), head_dst(head) {
        chunks_.push_back(static_cast<uint32_t>(kVocab / k.lanes));
        start();
    }

    bool enter(uint32_t) override { return true; }

    void run_chunk(uint32_t, uint32_t c) override {
        const int lanes = k.lanes;
        const int blocks = kDim / nn::kBlock;
        const int r0 = static_cast<int>(c) * lanes;
        float row_f[kDim];
        std::vector<const nn::Q8Block *> ptrs(static_cast<size_t>(lanes));
        constexpr int kEmbGroups = kDim / static_cast<int>(nn::Suzuw::kGroupSize);
        constexpr int kGrpSz = static_cast<int>(nn::Suzuw::kGroupSize);
        for (int i = 0; i < lanes; ++i) {
            const int row_id = r0 + i;
            if (emb.dtype == nn::Suzuw::DType::kFp16) {
                const uint8_t * p = emb.data + static_cast<size_t>(row_id) * kDim * 2;
                for (int d = 0; d < kDim; ++d) {
                    uint16_t h = 0;
                    std::memcpy(&h, p + d * 2, 2);
                    row_f[d] = refiner_ops::fp16_to_f32(h);
                }
            } else {
                const size_t base_grp = static_cast<size_t>(row_id) * kEmbGroups;
                const uint8_t * s_ptr = emb.scales() + base_grp * 2;
                const auto * q_ptr = reinterpret_cast<const int8_t *>(emb.quantized()) +
                                     static_cast<size_t>(row_id) * kDim;
                for (int g = 0; g < kEmbGroups; ++g) {
                    uint16_t sh = 0;
                    std::memcpy(&sh, s_ptr + g * 2, 2);
                    const float s = refiner_ops::fp16_to_f32(sh);
                    for (int j = 0; j < kGrpSz; ++j) {
                        row_f[g * kGrpSz + j] = static_cast<float>(q_ptr[g * kGrpSz + j]) * s;
                    }
                }
            }
            nn::Q8Block * dst_q = raw_dst + static_cast<size_t>(row_id) * blocks;
            refiner_ops::quantize_row_q8(row_f, kDim, dst_q);
            ptrs[static_cast<size_t>(i)] = dst_q;
        }
        k.pack(ptrs.data(), blocks, head_dst + static_cast<size_t>(c) * blocks * k.block_bytes);
    }
};

struct RefinerWeights {
    CompactVocab vocab;
    std::vector<float> small_params;
    std::vector<std::shared_ptr<void>> owners;
    const float * norm = nullptr;
    const nn::Q8Block * emb_raw = nullptr;
    PackedMatrix head;
    LayerWeights layers[kLayers];

    template<class Ops>
    bool load(const std::string & path, const nn::Kernels & k, nn::Pool & pool, int threads, std::string * err) {
        auto fail = [&](const std::string & msg) {
            if (err) *err = msg;
            return false;
        };
        std::string why;
        auto w = nn::Suzuw::open_path(path.c_str(), &why);
        if (!w) return fail(why.empty() ? "cannot open weight file" : why);
        if (w->arch() != nn::Suzuw::Arch::kArch2) return fail("unsupported model architecture");

        vocab.build(*w);

        constexpr size_t kPerLayerFloats =
            kDim + kDim + kHead + 3 * (kDim * 4 + kDim) + 2 * (kHeads * kDim + kHeads);
        small_params.resize(kDim + kLayers * kPerLayerFloats);
        size_t pos = 0;
        auto alloc_f = [&](size_t n) -> float * {
            float * p = small_params.data() + pos;
            pos += n;
            return p;
        };
        auto decode_into = [&](uint32_t tid, float * dst, size_t n) -> bool {
            const auto * tv = w->tensor(tid);
            if (!tv || tv->numel != n) return false;
            return nn::Suzuw::decode_to_f32(*tv, dst, n, &why);
        };

        float * norm_dst = alloc_f(kDim);
        if (!decode_into(1, norm_dst, kDim)) return fail(why);
        norm = norm_dst;

        std::vector<float> tmp_conv(kDim * 4);
        for (int l = 0; l < kLayers; ++l) {
            const uint32_t base = 2u + static_cast<uint32_t>(l) * 29u;
            LayerWeights & L = layers[l];
            float * n1 = alloc_f(kDim);
            float * n2 = alloc_f(kDim);
            float * on = alloc_f(kHead);
            if (!decode_into(base + 0, n1, kDim) || !decode_into(base + 1, n2, kDim) ||
                !decode_into(base + 2, on, kHead)) {
                return fail(why);
            }
            L.norm1 = n1;
            L.norm2 = n2;
            L.out_norm = on;
            for (int z = 0; z < 3; ++z) {
                float * cw = alloc_f(kDim * 4);
                float * cb = alloc_f(kDim);
                if (!decode_into(base + 3u + static_cast<uint32_t>(z * 2), tmp_conv.data(), kDim * 4) ||
                    !decode_into(base + 4u + static_cast<uint32_t>(z * 2), cb, kDim)) {
                    return fail(why);
                }
                for (int d = 0; d < kDim; ++d)
                    for (int tap = 0; tap < 4; ++tap) cw[tap * kDim + d] = tmp_conv[4 * d + tap];
                L.conv_w[z] = cw;
                L.conv_b[z] = cb;
            }
            float * bw = alloc_f(kHeads * kDim);
            float * bb = alloc_f(kHeads);
            float * lw = alloc_f(kHeads * kDim);
            float * lb = alloc_f(kHeads);
            if (!decode_into(base + 9u, bw, kHeads * kDim) || !decode_into(base + 10u, bb, kHeads) ||
                !decode_into(base + 11u, lw, kHeads * kDim) || !decode_into(base + 12u, lb, kHeads)) {
                return fail(why);
            }
            L.beta_w = bw;
            L.beta_b = bb;
            L.lam_w = lw;
            L.lam_b = lb;
        }

#if defined(__APPLE__) || defined(__ANDROID__) || defined(_WIN32)
        const bool use_cache = true;
#else
        const bool use_cache = std::getenv("SUZU_R8_CACHE_DIR") != nullptr;
#endif
        R8Cache cache(use_cache, path, true);
        const int64_t cache_tag = 20000000LL + k.cache_tag +
                                  static_cast<int64_t>(k.lanes) * 1000LL +
                                  static_cast<int64_t>(k.block_bytes);

        auto load_blob = [&](uint32_t part, size_t bytes, auto && fill) -> std::shared_ptr<void> {
            CacheKey key{};
            std::memcpy(key.sha256, w->sha256().data(), 32);
            key.part = part;
            std::shared_ptr<void> p;
            if (auto * cur = R8Cache::current) {
                p = cur->get(&key, sizeof key, cache_tag, bytes, fill);
            }
            if (!p) {
                void * raw = ::operator new(bytes, std::align_val_t(64), std::nothrow);
                if (!raw) return {};
                p = std::shared_ptr<void>(raw, [](void * q) { ::operator delete(q, std::align_val_t(64)); });
                fill(raw);
            }
            return p;
        };

        auto init_mat = [&](PackedMatrix & m, const char * base_ptr, size_t off, int rows, int cols) {
            m.data = base_ptr + off;
            m.rows = rows;
            m.cols = cols;
            m.groups = rows / k.lanes;
            m.blocks = cols / nn::kBlock;
            m.group_bytes = static_cast<size_t>(m.blocks) * k.block_bytes;
        };

        const size_t emb_raw_bytes = align_up(static_cast<size_t>(kVocab) * (kDim / nn::kBlock) * sizeof(nn::Q8Block));
        const size_t head_bytes = align_up(static_cast<size_t>(kVocab / k.lanes) * (kDim / nn::kBlock) * k.block_bytes);
        auto emb_owner = load_blob(0, emb_raw_bytes + head_bytes, [&](void * dst) {
            std::memset(dst, 0, emb_raw_bytes + head_bytes);
            auto * raw_q = static_cast<nn::Q8Block *>(dst);
            char * head_p = static_cast<char *>(dst) + emb_raw_bytes;
            UnpackEmbJob job(*w->tensor(0), k, raw_q, head_p);
            job.enter(0);
            pool.run(job, threads);
        });
        if (!emb_owner) return fail("out of memory");
        owners.push_back(emb_owner);
        emb_raw = static_cast<const nn::Q8Block *>(emb_owner.get());
        init_mat(head, static_cast<const char *>(emb_owner.get()), emb_raw_bytes, kVocab, kDim);

        auto mat_bytes = [&](int rows, int cols) -> size_t {
            return align_up(static_cast<size_t>(rows / k.lanes) * (cols / nn::kBlock) * k.block_bytes);
        };
        const size_t off_proj = 0;
        const size_t off_o = off_proj + mat_bytes(kProjRows, kDim);
        const size_t off_gu = off_o + mat_bytes(kDim, kDim);
        const size_t off_down = off_gu + mat_bytes(kGateUpRows, kDim);
        const size_t layer_bytes = off_down + mat_bytes(kDim, kFfn);

        for (int l = 0; l < kLayers; ++l) {
            const uint32_t base = 2u + static_cast<uint32_t>(l) * 29u;
            const MatrixSpec specs[4] = {
                {base + 13u, kProjRows, kDim, off_proj},
                {base + 17u, kDim, kDim, off_o},
                {base + 21u, kGateUpRows, kDim, off_gu},
                {base + 25u, kDim, kFfn, off_down},
            };
            auto layer_owner = load_blob(static_cast<uint32_t>(l + 1), layer_bytes, [&](void * dst) {
                std::memset(dst, 0, layer_bytes);
                UnpackLayerJob<Ops> job(*w, k, specs, 4, static_cast<char *>(dst));
                job.enter(0);
                pool.run(job, threads);
            });
            if (!layer_owner) return fail("out of memory");
            owners.push_back(layer_owner);
            const char * lp = static_cast<const char *>(layer_owner.get());
            LayerWeights & L = layers[l];
            init_mat(L.proj, lp, off_proj, kProjRows, kDim);
            init_mat(L.o, lp, off_o, kDim, kDim);
            init_mat(L.gate_up, lp, off_gu, kGateUpRows, kDim);
            init_mat(L.down, lp, off_down, kDim, kFfn);
        }
        return true;
    }
};

}  // namespace suzu::refiner_detail
