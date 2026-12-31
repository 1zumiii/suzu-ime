// 原生引擎的单测：用随机权重现造两种结构的小模型（UER、Pleroma 各两层），不需要下载模型。
// 用法：suzu_infer_test <临时目录>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "infer/infer.h"
#include "infer/native/kernels.h"
#include "model/suzu_model.h"

using namespace suzu;
namespace fs = std::filesystem;

namespace {

int g_fail = 0;
void check(bool ok, const std::string & what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) g_fail++;
}

std::mt19937 rng(20261225);
float uniform(float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(rng); }
std::vector<float> randoms(size_t n, float scale) {
    std::vector<float> v(n);
    for (auto & x : v) x = uniform(-scale, scale);
    return v;
}
bool same(const std::vector<float> & a, const std::vector<float> & b) {
    return a.size() == b.size() && !std::memcmp(a.data(), b.data(), a.size() * sizeof(float));
}

std::vector<nn::Q8Block> random_q8(size_t blocks) {
    std::vector<nn::Q8Block> v(blocks);
    for (auto & b : v) {
        const float d = uniform(0.0002f, 0.002f);
        float in[8] = {d};
        nn::half out[8];
        nn::kScalarKernels.to_half(in, 8, out);
        b.d = out[0];
        for (auto & q : b.q) q = (int8_t)std::uniform_int_distribution<int>(-127, 127)(rng);
    }
    return v;
}

// ------------------------------------------------------------------ 内核：各指令集与标量参照逐位一致
void test_kernels(const nn::Kernels & k) {
    const nn::Kernels & ref = nn::kScalarKernels;
    const std::string tag = std::string(k.name) + ": ";
    bool mat = true, quant = true;
    for (int blocks : {1, 24, 64, 96}) {
        const int n = blocks * nn::kBlock, out_rows = 16;
        auto w = random_q8((size_t)blocks * out_rows);
        for (int j = 0; j < nn::kBlock; j++) w[0].q[j] = j % 2 ? 127 : -127;   // 边界值
        const auto bias = randoms(out_rows, 1);
        for (int rows = 1; rows <= nn::kMaxTile; rows++) {
            auto x = randoms((size_t)n * rows, 3);
            for (int j = 0; j < nn::kBlock; j++) x[(size_t)j] = j % 2 ? 3.0f : -3.0f;
            if (rows == 3) std::fill(x.begin() + n, x.begin() + 2 * n, 0.0f);   // 全零行
            auto run = [&](const nn::Kernels & kk) {
                std::vector<uint8_t> q((size_t)n * rows);
                std::vector<float> d((size_t)blocks * rows), out((size_t)out_rows * rows);
                for (int r = 0; r < rows; r++) kk.quantize(x.data() + (size_t)r * n, blocks, q.data() + (size_t)r * n, d.data() + (size_t)r * blocks);
                const size_t bytes = kk.block_bytes * blocks;
                std::vector<unsigned char> raw(bytes + 64);
                void * group = raw.data() + (64 - (uintptr_t)raw.data() % 64) % 64;
                for (int g = 0; g < out_rows / kk.lanes; g++) {
                    std::vector<const nn::Q8Block *> src;
                    for (int i = 0; i < kk.lanes; i++) src.push_back(w.data() + (size_t)(g * kk.lanes + i) * blocks);
                    kk.pack(src.data(), blocks, group);
                    kk.matmul(group, blocks, q.data(), d.data(), rows, bias.data() + g * kk.lanes, out.data() + g * kk.lanes, out_rows);
                }
                out.insert(out.end(), d.begin(), d.end());
                return out;
            };
            const auto a = run(ref), b = run(k);
            mat = mat && std::equal(a.begin(), a.begin() + out_rows * rows, b.begin());
            quant = quant && std::equal(a.begin() + out_rows * rows, a.end(), b.begin() + out_rows * rows);
        }
    }
    check(mat, tag + "matmul 与标量参照逐位一致");
    check(quant, tag + "激活的缩放系数与标量参照逐位一致");

    auto unary = [&](const char * name, const std::function<std::vector<float>(const nn::Kernels &)> & f) {
        const auto a = f(ref), b = f(k);
        bool finite = true;
        for (float v : a) finite = finite && std::isfinite(v);
        check(finite && same(a, b), tag + name + " 与标量参照逐位一致");
    };
    const auto x = randoms(768, 8), w1 = randoms(768, 2), b1 = randoms(768, 1);
    unary("norm", [&](const nn::Kernels & kk) { std::vector<float> o(768); kk.norm(x.data(), w1.data(), b1.data(), 1e-5f, 768, o.data()); return o; });
    unary("gelu", [&](const nn::Kernels & kk) {
        auto o = x;
        o[0] = 0; o[1] = -60; o[2] = 60; o[3] = -1000; o[4] = 1000;
        kk.gelu(o.data(), 768);
        return o;
    });
    unary("embed", [&](const nn::Kernels & kk) {
        std::mt19937 keep = rng;
        rng.seed(7);
        auto q = random_q8(24);
        rng = keep;
        std::vector<float> o(768);
        kk.embed(q.data(), x.data(), 768, o.data());
        return o;
    });
    for (int n : {1, 7, 8, 31, 100}) {
        std::vector<nn::half> kv(128 * 64), vv(128 * 64);
        const auto kf = randoms(kv.size(), 4), vf = randoms(vv.size(), 4), q = randoms(64, 4);
        ref.to_half(kf.data(), (int)kv.size(), kv.data());
        ref.to_half(vf.data(), (int)vv.size(), vv.data());
        std::vector<nn::half> kv2(kv.size());
        k.to_half(kf.data(), (int)kv.size(), kv2.data());
        std::vector<int32_t> cells;
        for (int i = 0; i < n; i++) cells.push_back((i * 37) % 128);
        unary(("attend n=" + std::to_string(n)).c_str(), [&](const nn::Kernels & kk) {
            std::vector<float> s((size_t)n + 8), o(64), o2(64);
            kk.attend(q.data(), kv.data(), vv.data(), cells.data(), n, s.data(), o.data());
            kk.diff(o.data(), q.data(), 0.3f, o2.data());
            o.insert(o.end(), o2.begin(), o2.end());
            return o;
        });
        if (n == 100) check(kv == kv2, tag + "fp16 转换与标量参照逐位一致");
    }
    const auto lg = randoms(5142, 15);
    float p1, p2; double l1, l2;
    ref.normalizer(lg.data(), 5142, &p1, &l1);
    k.normalizer(lg.data(), 5142, &p2, &l2);
    double exact = 0;
    for (float v : lg) exact += std::exp((double)v - p1);
    check(p1 == p2 && l1 == l2 && std::fabs(l1 - std::log(exact)) < 1e-6, tag + "normalizer 与双精度公式相差不到 1e-6");
}

// ------------------------------------------------------------------ 造一个 GGUF
struct Writer {
    std::string s;
    template<class T> void put(T v) { s.append(reinterpret_cast<const char *>(&v), sizeof v); }
    void str(const std::string & v) { put<uint64_t>(v.size()); s += v; }
};

constexpr int kVocab = 101;   // 故意不是 8 或 16 的倍数
constexpr int kCtx = 64;

std::string make_model(bool diff) {
    struct T { std::string name; int64_t cols, rows; int type; std::string data; };
    std::vector<T> ts;
    auto f32 = [&](const std::string & n, int64_t cols, int64_t rows, float scale, float base = 0) {
        auto v = randoms((size_t)(cols * rows), scale);
        for (auto & x : v) x += base;
        ts.push_back({n, cols, rows, 0, std::string(reinterpret_cast<const char *>(v.data()), v.size() * 4)});
    };
    auto q8 = [&](const std::string & n, int64_t cols, int64_t rows) {
        auto v = random_q8((size_t)(cols / 32 * rows));
        ts.push_back({n, cols, rows, 8, std::string(reinterpret_cast<const char *>(v.data()), v.size() * 34)});
    };
    const int qkv = diff ? 3104 : 2304;
    q8("token_embd.weight", 768, kVocab);
    f32("position_embd.weight", 768, kCtx, 0.05f);
    f32("output_norm.weight", 768, 1, 0.2f, 1);
    f32("output_norm.bias", 768, 1, 0.1f);
    for (int l = 0; l < 2; l++) {
        const std::string b = "blk." + std::to_string(l) + ".";
        f32(b + "attn_norm.weight", 768, 1, 0.2f, 1); f32(b + "attn_norm.bias", 768, 1, 0.1f);
        f32(b + "ffn_norm.weight", 768, 1, 0.2f, 1);  f32(b + "ffn_norm.bias", 768, 1, 0.1f);
        q8(b + "attn_qkv.weight", 768, qkv);          f32(b + "attn_qkv.bias", qkv, 1, 0.1f);
        q8(b + "attn_output.weight", 768, 768);       f32(b + "attn_output.bias", 768, 1, 0.1f);
        q8(b + "ffn_up.weight", 768, 3072);           f32(b + "ffn_up.bias", 3072, 1, 0.1f);
        q8(b + "ffn_down.weight", 3072, 768);         f32(b + "ffn_down.bias", 768, 1, 0.1f);
    }
    Writer w;
    w.s = "GGUF";
    w.put<uint32_t>(3);
    w.put<uint64_t>(ts.size());
    std::vector<std::pair<std::string, uint32_t>> ints = {{"gpt2.context_length", kCtx}, {"gpt2.embedding_length", 768},
        {"gpt2.block_count", 2}, {"gpt2.feed_forward_length", 3072}, {"gpt2.attention.head_count", diff ? 24 : 12},
        {"gpt2.attention.head_count_kv", 12}, {"gpt2.attention.key_length", 64}, {"gpt2.attention.value_length", 64}};
    w.put<uint64_t>(ints.size() + 3);
    w.str("general.architecture"); w.put<uint32_t>(8); w.str("gpt2");
    w.str("gpt2.attention.layer_norm_epsilon"); w.put<uint32_t>(6); w.put<float>(1e-5f);
    w.str("tokenizer.ggml.tokens"); w.put<uint32_t>(9); w.put<uint32_t>(8); w.put<uint64_t>(3); w.str("a"); w.str(""); w.str("字");
    for (auto & kv : ints) { w.str(kv.first); w.put<uint32_t>(4); w.put<uint32_t>(kv.second); }
    uint64_t off = 0;
    for (auto & t : ts) {
        w.str(t.name); w.put<uint32_t>(2); w.put<uint64_t>((uint64_t)t.cols); w.put<uint64_t>((uint64_t)t.rows);
        w.put<uint32_t>((uint32_t)t.type); w.put<uint64_t>(off);
        off += (t.data.size() + 31) / 32 * 32;
    }
    w.s.resize((w.s.size() + 31) / 32 * 32);
    for (auto & t : ts) { w.s += t.data; w.s.resize(w.s.size() + (32 - t.data.size() % 32) % 32); }
    return w.s;
}

void write(const fs::path & p, const std::string & s) { std::ofstream(p, std::ios::binary) << s; }

std::shared_ptr<infer::Weights> load(const fs::path & p, std::string * err = nullptr) {
    infer::LoadOptions o;
    o.path = p.string();
    return infer::load_weights(o, err);
}

std::unique_ptr<infer::Session> session(std::shared_ptr<infer::Weights> w, int threads, int cells = 256, int poll = 0) {
    infer::SessionOptions o;
    o.seq_max = 16; o.n_ctx = cells; o.n_batch = 128; o.n_threads = threads; o.poll = poll;
    return infer::new_session(std::move(w), o, nullptr, nullptr);
}

std::vector<float> logits(infer::Session & s, int i) {
    const auto r = s.row(i);
    if (!r.logits) return {};
    std::vector<float> v(r.logits, r.logits + kVocab);
    v.push_back(r.peak);
    v.push_back((float)r.lse);
    return v;
}

void test_model(const fs::path & path, const std::string & tag) {
    auto w = load(path);
    check(w && w->meta().n_vocab == kVocab && w->meta().n_layer == 2 && w->meta().n_ctx_train == kCtx, tag + "加载合成模型");
    if (!w) return;
    const std::vector<Token> toks = {2, 5, 9, 33, 100, 7, 8, 1, 64, 20, 3, 77};
    const int n = (int)toks.size();

    // 参照：单线程、逐字解码
    auto one = session(w, 1);
    std::vector<std::vector<float>> ref;
    for (int i = 0; i < n; i++) {
        infer::Batch b;
        b.add(toks[(size_t)i], i, 0, true);
        if (one->decode(b, 1) != 0) break;
        ref.push_back(logits(*one, 0));
    }
    bool finite = (int)ref.size() == n;
    for (auto & r : ref) for (float v : r) finite = finite && std::isfinite(v);
    check(finite, tag + "逐字解码");
    if (!finite) return;

    // 命中时只走入口心跳。用原始批次下标读取混合输出，包含最后一行命中和不请求输出的行。
    {
        infer::SessionOptions opt;
        opt.n_ctx = 8;
        opt.seq_max = 4;
        opt.n_batch = 16;
        opt.n_threads = 3;
        opt.cache_prefixes = true;
        auto cached = infer::new_session(w, opt, nullptr, nullptr);
        std::atomic<bool> stop{false};
        std::atomic<uint64_t> beats{0};
        cached->set_abort(&stop, &beats);
        infer::Batch first;
        for (int i = 0; i < 4; i++) first.add(toks[i], i, 0, true);
        bool ok = cached->decode(first, 3) == 0 && beats > 1;
        const auto peak = cached->row(3).peak;
        const auto lse = cached->row(3).lse;
        cached->seq_rm(0, 0);
        beats = 0;
        ok = ok && cached->decode(first, 3) == 0 && beats == 1 && same(logits(*cached, -1), ref[3]) &&
             cached->row(3).peak == peak && cached->row(3).lse == lse;
        check(ok, tag + "完整前缀命中跳过推理，归一化项不变");

        cached->seq_rm(0, 0);
        infer::Batch mixed;
        mixed.add(toks[0], 0, std::vector<int>{0, 1}, false);
        mixed.add(toks[1], 1, 0, true);
        mixed.add(50, 1, 1, true);
        mixed.add(toks[2], 2, 0, false);
        mixed.add(toks[3], 3, 0, true);
        infer::Batch other;
        other.add(toks[0], 0, 1, false);
        other.add(50, 1, 1, true);
        ok = one->decode(other, 1) == 0 && cached->decode(mixed, 3) == 0 &&
             !cached->row(0).logits && same(logits(*cached, 1), ref[1]) &&
             same(logits(*cached, 2), logits(*one, 1)) && !cached->row(3).logits &&
             same(logits(*cached, -1), ref[3]);
        check(ok, tag + "命中与未命中混排、多序列共写、部分输出");
        cached->seq_cp(0, 2, 2);
        infer::Batch invalid;
        invalid.add(toks[2], 2, std::vector<int>{1, 2}, true);
        check(cached->decode(invalid, 3) != 0 && !cached->row(0).logits,
              tag + "拒绝把不同前文的 KV 写入同一格子");
        cached->seq_rm(2, 0);

        cached->clear_prefix_cache();
        infer::Batch next;
        next.add(toks[4], 4, 0, true);
        ok = cached->decode(next, 3) == 0 && same(logits(*cached, 0), ref[4]);
        cached->seq_rm(0, 0);
        beats = 0;
        ok = ok && cached->decode(first, 3) == 0 && beats > 1;
        check(ok, tag + "切换输入段后旧前缀失效，活跃序列可继续解码");
        cached->seq_rm(0, 0);
        stop = true;
        ok = cached->decode(first, 3) != 0 && !cached->row(0).logits;
        stop = false;
        ok = ok && cached->decode(first, 3) == 0 && same(logits(*cached, 0), ref[0]);
        check(ok, tag + "全命中批次响应取消并回滚序列");

        cached->clear();
        beats = 0;
        ok = cached->decode(first, 3) == 0 && beats > 1;
        for (int i = 4; i < n && ok; i++) {
            cached->seq_rm(0, 0);
            infer::Batch b;
            for (int j = 0; j < 8; j++) b.add(toks[(i + j) % n], j, 0, true);
            ok = cached->decode(b, 3) == 0;
        }
        cached->seq_rm(0, 0);
        check(ok && cached->decode(first, 3) == 0 && same(logits(*cached, -1), ref[3]),
              tag + "清空与格子耗尽后优先淘汰缓存，不缩减可用容量");

        // 上一批的热节点在本批命中后又被 128 个新节点挤掉，返回的行仍须有效。
        opt.n_ctx = 256;
        opt.n_batch = 256;
        opt.seq_max = 130;
        cached = infer::new_session(w, opt, nullptr, nullptr);
        cached->set_abort(&stop, &beats);
        infer::Batch hot;
        hot.add(toks[0], 0, 0, true);
        ok = cached->decode(hot, 3) == 0;
        cached->seq_rm(0, 0);
        infer::Batch crowded;
        crowded.add(toks[0], 0, 0, true);
        for (int i = 0; i < 64; i++) {
            crowded.add(10 + i, 0, i + 1, true);
            crowded.add(toks[0], 1, i + 1, true);
        }
        ok = ok && cached->decode(crowded, 3) == 0 && cached->decoded_rows() == 128 &&
             same(logits(*cached, 0), ref[0]) && !same(logits(*cached, 2), logits(*cached, 4));
        cached->seq_rm(0, 0);
        ok = ok && cached->decode(hot, 3) == 0 && cached->decoded_rows() == 1;
        check(ok, tag + "容量上限、同尾字不同前文、淘汰后仍能读取本批输出");
    }

    for (int threads : {1, 2, 4}) {
        auto s = session(w, threads, 256, threads == 4 ? 50 : 0);
        infer::Batch b;
        for (int i = 0; i < n; i++) b.add(toks[(size_t)i], i, 3, true);
        bool ok = s->decode(b, threads) == 0;
        for (int i = 0; ok && i < n; i++) ok = same(logits(*s, i), ref[(size_t)i]);
        check(ok, tag + "整段一次解码与逐字解码逐位相同（" + std::to_string(threads) + " 线程）");

        // 分叉：两条序列共享前 6 个字，各自续不同的字，与别的序列混在同一批，只有部分字要输出
        s->clear();
        infer::Batch pre;
        for (int i = 0; i < 6; i++) pre.add(toks[(size_t)i], i, 0, false);
        ok = s->decode(pre, threads) == 0 && !s->row(0).logits;
        s->seq_cp(0, 1, -1);
        s->seq_cp(0, 2, 4);
        infer::Batch mix;
        mix.add(50, 6, 1, true);
        mix.add(toks[4], 4, 2, false);
        mix.add(toks[6], 6, 0, true);
        mix.add(toks[5], 5, 2, true);
        ok = ok && s->decode(mix, threads) == 0;
        check(ok && same(logits(*s, 2), ref[6]) && same(logits(*s, 3), ref[5]) && same(logits(*s, -1), ref[5]) && !s->row(1).logits &&
              !same(logits(*s, 0), ref[6]), tag + "分叉、混批、部分输出与逐字解码逐位相同");

        // 一个字同时写进多条序列，再截断重算
        s->clear();
        infer::Batch multi;
        for (int i = 0; i < 5; i++) multi.add(toks[(size_t)i], i, std::vector<int>{4, 5}, i == 4);
        multi.add(toks[5], 5, 5, true);
        ok = s->decode(multi, threads) == 0 && same(logits(*s, 4), ref[4]) && same(logits(*s, 5), ref[5]);
        s->seq_rm(5, 3);
        infer::Batch again;
        again.add(toks[3], 3, 5, true);
        ok = ok && s->decode(again, threads) == 0 && same(logits(*s, 0), ref[3]);
        infer::Batch cont;
        cont.add(toks[5], 5, 4, true);
        ok = ok && s->decode(cont, threads) == 0 && same(logits(*s, 0), ref[5]);
        check(ok, tag + "多序列共写与截断后，两条序列互不影响");
    }

    // 容量、非法输入与取消：失败时不留下半截状态
    auto s = session(w, 2, 8);
    infer::Batch head;
    for (int i = 0; i < 6; i++) head.add(toks[(size_t)i], i, 0, i == 5);
    bool ok = s->decode(head, 2) == 0;
    auto expect_fail = [&](const std::function<void(infer::Batch &)> & fill, const char * what) {
        infer::Batch b;
        fill(b);
        check(s->decode(b, 2) != 0 && !s->row(0).logits, tag + what);
    };
    expect_fail([&](infer::Batch & b) { for (int i = 6; i < 12; i++) b.add(toks[(size_t)i], i, 0, true); }, "格子不够时报错");
    expect_fail([&](infer::Batch & b) { b.add(1, 9, 0, true); }, "位置不连续时报错");
    expect_fail([&](infer::Batch & b) { b.add(kVocab, 6, 0, true); }, "字编号越界时报错");
    expect_fail([&](infer::Batch & b) { b.add(1, 0, 16, true); }, "序列号越界时报错");
    expect_fail([&](infer::Batch &) {}, "空批次报错");
    std::atomic<bool> flag{true};
    std::atomic<uint64_t> beats{0};
    s->set_abort(&flag, &beats);
    expect_fail([&](infer::Batch & b) { b.add(toks[6], 6, 0, true); }, "取消标志生效");
    flag = false;
    beats = 0;
    infer::Batch next;
    next.add(toks[6], 6, 0, true);
    ok = ok && s->decode(next, 2) == 0 && same(logits(*s, 0), ref[6]);
    check(ok && beats > 10, tag + "失败与取消之后接着解码，结果不变，心跳在走");

    // 途中取消：反复在随机时刻置位，之后仍能算对
    auto big = session(w, 4);
    std::atomic<bool> stop{false};
    big->set_abort(&stop, nullptr);
    int cancelled = 0;
    ok = true;
    double full_us = 0;   // 不取消时一次要多久：取消时刻在它的 0～1.5 倍之间扫过
    for (int t = -1; t < 60 && ok; t++) {
        stop = false;
        big->clear();
        infer::Batch b;
        for (int q = 0; q < 8; q++) for (int i = 0; i < n; i++) b.add(toks[(size_t)i], i, q, i == n - 1);
        const auto t0 = std::chrono::steady_clock::now();
        if (t < 0) {
            ok = big->decode(b, 2) == 0;
            full_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
            continue;
        }
        std::thread killer([&] { std::this_thread::sleep_for(std::chrono::microseconds((int)(full_us * t / 40))); stop = true; });
        const int rc = big->decode(b, 1 + t % 4);
        killer.join();
        if (rc) { cancelled++; continue; }
        ok = same(logits(*big, n - 1), ref[(size_t)n - 1]);
    }
    check(ok, tag + "途中取消（60 次里取消 " + std::to_string(cancelled) + " 次）");

    // 共用线程池
    infer::SessionOptions so;
    so.seq_max = 2; so.n_ctx = 32; so.n_batch = 16;
    auto child = infer::new_session(w, so, big->threads(), nullptr);
    big.reset();
    infer::Batch b;
    for (int i = 0; i < n; i++) b.add(toks[(size_t)i], i, 0, true);
    check(child && child->decode(b, 4) == 0 && same(logits(*child, n - 1), ref[(size_t)n - 1]), tag + "共用线程池，父会话销毁后可用");
}

// 解码途中从 CPU 切到显卡：前几个字的 KV 在 CPU 上算，切换后接着算，结果不变
void test_gpu_switch(const fs::path & path, const std::string & tag) {
    const char * mode = std::getenv("SUZU_GPU");
    if (!mode || std::string(mode) != "late") return;
    auto w = load(path);
    const std::vector<Token> toks = {2, 5, 9, 33, 100, 7, 8, 1, 64, 20, 3, 77};
    auto run = [&](infer::Session & s, int from, int to) {
        infer::Batch b;
        for (int i = from; i < to; i++) b.add(toks[(size_t)i], i, 0, i + 1 == to);
        return s.decode(b, 2) == 0 ? logits(s, to - from - 1) : std::vector<float>();
    };
    auto ref = session(w, 1);
    const auto want = run(*ref, 0, 12);          // 准备显卡要几百毫秒，这一次还在 CPU 上
    const bool cpu = ref->gpu_note() == "preparing";
    auto s = session(w, 2);
    const auto head = run(*s, 0, 6);
    for (int t = 0; t < 500 && s->gpu_note() == "preparing"; t++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        infer::Batch b;
        b.add(3, 0, 1, true);
        s->decode(b, 2);
        s->seq_rm(1, 0);
    }
    const bool on = s->gpu_note().rfind("on: ", 0) == 0;
    check(cpu && on && !head.empty() && same(run(*s, 6, 12), want), tag + "途中切到显卡后接着解码，结果不变");
}

// 显卡中途出错：那一次失败，之后换任何上文都能在 CPU 上接着算，分数与从头计算一致
void test_gpu_fail(const fs::path & dir, const std::string & file, const std::string & tag) {
    const fs::path vocab = dir / "vocab.txt";
    std::string lines;
    for (int i = 0; i < kVocab; i++) lines += "t" + std::to_string(i) + "\n";
    write(vocab, lines);
    ModelOptions opt;
    opt.model_path = (dir / file).string();
    opt.vocab_path = vocab.string();
    opt.n_threads = 2;
    std::string err;
    auto m = SuzuModel::load(opt, &err);
    check(m != nullptr, tag + "加载模型 " + err);
    if (!m) return;
    auto ctx = [](Token first) {
        TokenSeq t{kBosToken};
        for (int i = 0; i < 6; i++) t.push_back(first + i);
        return t;
    };
    const std::vector<TokenSeq> cands = {{20, 30}, {21, 31}, {22}};
    const bool two = m->prepare(ctx(10), nullptr) && m->prepare(ctx(30), nullptr);   // 两个上文槽都有内容
    const bool on = m->gpu_note().rfind("on: ", 0) == 0;
    const bool failed = !m->prepare(ctx(50), nullptr);
    check(two && on && failed && m->gpu_note().rfind("off: ", 0) == 0, tag + "第 3 次解码时显卡出错，改用 CPU");
    check(!m->has_context(ctx(10)) && !m->has_context(ctx(30)), tag + "出错后不再把丢失的上文当作有效");
    std::vector<double> got, want;
    check(m->score(ctx(70), cands, &got, nullptr), tag + "出错后换新上文，下一次就能打分");
    m->reset();
    check(m->score(ctx(70), cands, &want, nullptr) && got == want, tag + "出错后的分数与从头计算一致");
}

void test_bad_files(const fs::path & dir, const std::string & good) {
    const auto p = dir / "bad.gguf";
    std::string err;
    check(!load(dir / "missing.gguf", &err) && !err.empty(), "文件不存在时报错");
    bool ok = true;
    for (size_t n : {size_t{0}, size_t{3}, size_t{20}, size_t{200}, size_t{1500}, good.size() / 2, good.size() - 40}) {
        write(p, good.substr(0, n));
        ok = ok && !load(p);
    }
    check(ok, "截断的文件都被拒绝");
    // 随机改坏文件头：可以加载也可以拒绝，但不能崩溃（配合 ASan 运行）
    std::string h = good;
    int rejected = 0;
    for (int t = 0; t < 40; t++) {
        const size_t at = std::uniform_int_distribution<size_t>(4, 2500)(rng);
        const char old = h[at];
        h[at] = (char)std::uniform_int_distribution<int>(0, 255)(rng);
        { std::fstream f(p, std::ios::binary | std::ios::out | std::ios::trunc); f << h; }
        if (!load(p)) rejected++;
        h[at] = old;
    }
    check(rejected > 0, "改坏的文件头不崩溃（40 次里拒绝 " + std::to_string(rejected) + " 次）");
}

void test_cache(const fs::path & dir, const fs::path & model) {
    if (!std::getenv("SUZU_R8_CACHE_DIR")) return;
    const fs::path cache = std::getenv("SUZU_R8_CACHE_DIR");
    auto run = [&] {
        auto w = load(model);
        auto s = session(w, 1);
        infer::Batch b;
        b.add(2, 0, 0, false);
        b.add(9, 1, 0, true);
        s->decode(b, 1);
        return logits(*s, 1);
    };
    const auto a = run();
    int files = 0;
    for (auto & e : fs::directory_iterator(cache)) {
        files++;
        std::fstream f(e.path(), std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(100);
        f.put('!');
    }
    const auto b = run();
    fs::remove_all(cache);
    write(cache, "not a directory");
    const auto c = run();
    check(files > 0 && same(a, b) && same(a, c), "重排缓存被改坏或目录不可用时结果不变（" + std::to_string(files) + " 个文件）");
    fs::remove(cache);
    (void)dir;
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 64;
    const fs::path dir = argv[1];
    fs::create_directories(dir);
    const auto & k = nn::best_kernels();
    std::printf("kernels: %s\n", k.name);
    if (const char * requested = std::getenv("SUZU_KERNEL"); requested && std::strcmp(requested, "i8mm") == 0)
        check(std::strcmp(k.name, requested) == 0, "i8mm 内核已启用");
    test_kernels(k);
    const std::string uer = make_model(false), pleroma = make_model(true);
    write(dir / "uer.gguf", uer);
    write(dir / "pleroma.gguf", pleroma);
    const char * gpu = std::getenv("SUZU_GPU");
    if (gpu && std::string(gpu) == "fail") {
        test_gpu_fail(dir, "uer.gguf", "uer: ");
        test_gpu_fail(dir, "pleroma.gguf", "pleroma: ");
        std::printf(g_fail ? "%d FAILED\n" : "ALL OK\n", g_fail);
        return g_fail ? 1 : 0;
    }
    test_model(dir / "uer.gguf", "uer: ");
    test_model(dir / "pleroma.gguf", "pleroma: ");
    test_gpu_switch(dir / "uer.gguf", "uer: ");
    test_gpu_switch(dir / "pleroma.gguf", "pleroma: ");
    test_bad_files(dir, uer);
    test_cache(dir, dir / "uer.gguf");
    std::printf(g_fail ? "%d FAILED\n" : "ALL OK\n", g_fail);
    return g_fail ? 1 : 0;
}
