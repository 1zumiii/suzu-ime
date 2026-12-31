// 精排推理引擎与 .suzuw v1.0 加载器单元测试（不依赖外部权重文件，现场合成测试包）。
// 用法：suzu_refiner_test [临时目录] [权重文件]。有显卡时另外对照显卡与 CPU，默认用合成的权重
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "infer/infer.h"
#include "infer/native/kernels.h"
#include "infer/native/suzuw.h"
#include "infer/sha256.h"
#include "model/refiner.h"
#include "model/refiner_ops.h"
#include "model/refiner_ops_x86.h"

namespace {

namespace fs = std::filesystem;
using suzu::Refiner;
using suzu::nn::Suzuw;

int g_fail = 0;

void check(bool ok, const std::string & msg) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", msg.c_str());
    if (!ok) ++g_fail;
}

void put_u16(std::vector<uint8_t> & buf, size_t off, uint16_t v) {
    std::memcpy(buf.data() + off, &v, sizeof v);
}

void put_u32(std::vector<uint8_t> & buf, size_t off, uint32_t v) {
    std::memcpy(buf.data() + off, &v, sizeof v);
}

void put_u64(std::vector<uint8_t> & buf, size_t off, uint64_t v) {
    std::memcpy(buf.data() + off, &v, sizeof v);
}

uint64_t align64(uint64_t v) { return (v + 63ull) & ~63ull; }

void resign(std::vector<uint8_t> & buf) {
    if (buf.size() < 64) return;
    put_u64(buf, 24, static_cast<uint64_t>(buf.size()));
    uint8_t digest[32];
    suzu::Sha256 sha;
    sha.update(buf.data(), 32);
    sha.update(buf.data() + 64, buf.size() - 64);
    sha.final(digest);
    std::memcpy(buf.data() + 32, digest, 32);
}

struct SynthSpec {
    Suzuw::DType dtype;
    uint8_t ndim;
    uint32_t shape[4];
};

std::vector<SynthSpec> make_schema(Suzuw::Arch arch, Suzuw::Profile profile) {
    const auto blk_dt = profile == Suzuw::Profile::kPack4 ? Suzuw::DType::kQ4G128
                      : profile == Suzuw::Profile::kPack8 ? Suzuw::DType::kQ8G128
                                                          : Suzuw::DType::kFp16;
    const auto emb_dt = profile == Suzuw::Profile::kFull16 ? Suzuw::DType::kFp16 : Suzuw::DType::kQ8G128;
    std::vector<SynthSpec> out;
    auto push1 = [&](Suzuw::DType dt, uint32_t a) { out.push_back({dt, 1, {a, 0, 0, 0}}); };
    auto push2 = [&](Suzuw::DType dt, uint32_t a, uint32_t b) { out.push_back({dt, 2, {a, b, 0, 0}}); };
    auto push3 = [&](Suzuw::DType dt, uint32_t a, uint32_t b, uint32_t c) { out.push_back({dt, 3, {a, b, c, 0}}); };
    auto push_mat = [&](uint32_t od, uint32_t id) {
        push3(blk_dt, od / 4, id / 4, 8);
        push2(Suzuw::DType::kFp16, 256, 8);
        push2(Suzuw::DType::kFp16, 16, 256);
        push1(Suzuw::DType::kFp16, 1);
    };
    push2(emb_dt, 8192, 768);
    push1(Suzuw::DType::kFp16, 768);
    for (int l = 0; l < 12; ++l) {
        push1(Suzuw::DType::kFp16, 768);
        push1(Suzuw::DType::kFp16, 768);
        if (arch == Suzuw::Arch::kArch1) {
            push_mat(768, 768);
            push_mat(768, 768);
            push_mat(768, 768);
            push_mat(768, 768);
            push_mat(2048, 768);
            push_mat(2048, 768);
            push_mat(768, 2048);
        } else {
            push1(Suzuw::DType::kFp16, 64);
            for (int c = 0; c < 3; ++c) {
                push3(Suzuw::DType::kFp16, 768, 1, 4);
                push1(Suzuw::DType::kFp16, 768);
            }
            for (int p = 0; p < 2; ++p) {
                push2(Suzuw::DType::kFp16, 12, 768);
                push1(Suzuw::DType::kFp16, 12);
            }
            push_mat(3072, 768);
            push_mat(768, 768);
            push_mat(4096, 768);
            push_mat(768, 2048);
        }
    }
    return out;
}

uint64_t calc_bytes(const SynthSpec & s) {
    uint64_t n = 1;
    for (int d = 0; d < s.ndim; ++d) n *= s.shape[d];
    if (s.dtype == Suzuw::DType::kFp16) return n * 2;
    if (s.dtype == Suzuw::DType::kQ8G128) return (n / 128) * 2 + n;
    return (n / 128) * 2 + n / 2;
}

struct BuiltFile {
    std::vector<uint8_t> bytes;
    uint64_t vocab_offset = 0;
    uint64_t vocab_bytes = 0;
    uint64_t table_offset = 0;
    uint64_t data_offset = 0;
    std::vector<uint64_t> tensor_offsets;
};

BuiltFile build_synth(Suzuw::Arch arch, Suzuw::Profile profile, bool fill_random, uint32_t seed = 42) {
    const auto specs = make_schema(arch, profile);

    std::vector<uint32_t> voff;
    voff.reserve(8193);
    voff.push_back(0);
    std::string vstr;
    const char * specials[4] = {"<PAD>", "<UNK>", "<BOS>", "<EOS>"};
    for (int i = 0; i < 8192; ++i) {
        std::string tok = i < 4 ? specials[i] : ("t" + std::to_string(i));
        vstr += tok;
        voff.push_back(static_cast<uint32_t>(vstr.size()));
    }
    const uint64_t vocab_offset = 128;
    const uint64_t vocab_bytes = (8193ull * 4ull) + vstr.size();
    const uint64_t table_offset = align64(vocab_offset + vocab_bytes);
    const uint64_t table_bytes = specs.size() * 40ull;
    const uint64_t data_offset = align64(table_offset + table_bytes);

    std::vector<uint64_t> offsets(specs.size());
    std::vector<uint64_t> sizes(specs.size());
    uint64_t cursor = 0;
    for (size_t i = 0; i < specs.size(); ++i) {
        offsets[i] = align64(cursor);
        sizes[i] = calc_bytes(specs[i]);
        cursor = offsets[i] + sizes[i];
    }
    const uint64_t data_bytes = cursor;
    const uint64_t total_size = data_offset + data_bytes;

    BuiltFile bf;
    bf.bytes.assign(static_cast<size_t>(total_size), 0);
    bf.vocab_offset = vocab_offset;
    bf.vocab_bytes = vocab_bytes;
    bf.table_offset = table_offset;
    bf.data_offset = data_offset;
    bf.tensor_offsets = offsets;

    const uint8_t magic[8] = {'S', 'U', 'Z', 'U', 'W', '\0', '\r', '\n'};
    std::memcpy(bf.bytes.data(), magic, 8);
    put_u16(bf.bytes, 8, 1);
    put_u16(bf.bytes, 10, 0);
    put_u16(bf.bytes, 12, static_cast<uint16_t>(arch));
    put_u16(bf.bytes, 14, static_cast<uint16_t>(profile));
    put_u32(bf.bytes, 16, 0);
    put_u32(bf.bytes, 20, static_cast<uint32_t>(specs.size()));
    put_u64(bf.bytes, 24, total_size);

    put_u64(bf.bytes, 64, vocab_offset);
    put_u64(bf.bytes, 72, vocab_bytes);
    put_u64(bf.bytes, 80, table_offset);
    put_u64(bf.bytes, 88, table_bytes);
    put_u64(bf.bytes, 96, data_offset);
    put_u64(bf.bytes, 104, data_bytes);
    put_u32(bf.bytes, 112, 8192);
    put_u32(bf.bytes, 116, 64);
    put_u64(bf.bytes, 120, 0);

    std::memcpy(bf.bytes.data() + vocab_offset, voff.data(), voff.size() * 4);
    std::memcpy(bf.bytes.data() + vocab_offset + voff.size() * 4, vstr.data(), vstr.size());

    std::mt19937 rng(seed);
    constexpr uint16_t kFp16One = 0x3C00u;
    const uint16_t small_scale = suzu::refiner_ops::f32_to_fp16(0.004f);
    for (size_t i = 0; i < specs.size(); ++i) {
        const size_t ep = static_cast<size_t>(table_offset + i * 40);
        put_u32(bf.bytes, ep + 0, static_cast<uint32_t>(i));
        bf.bytes[ep + 4] = static_cast<uint8_t>(specs[i].dtype);
        bf.bytes[ep + 5] = specs[i].ndim;
        put_u16(bf.bytes, ep + 6, 0);
        for (int d = 0; d < 4; ++d) put_u32(bf.bytes, ep + 8 + d * 4, specs[i].shape[d]);
        put_u64(bf.bytes, ep + 24, offsets[i]);
        put_u64(bf.bytes, ep + 32, sizes[i]);

        uint64_t numel = 1;
        for (int d = 0; d < specs[i].ndim; ++d) numel *= specs[i].shape[d];
        const size_t base = static_cast<size_t>(data_offset + offsets[i]);

        if (specs[i].dtype == Suzuw::DType::kFp16) {
            if (fill_random) {
                const bool is_norm = (i == 1) || (arch == Suzuw::Arch::kArch2 && i >= 2 &&
                                                  (((i - 2) % 29) <= 2));
                const bool is_beta_scalar = (arch == Suzuw::Arch::kArch2 && i >= 2 &&
                                             (((i - 2) % 29) >= 13) && ((((i - 2) % 29) - 13) % 4 == 3));
                for (uint64_t k = 0; k < numel; ++k) {
                    float val = 0.0f;
                    if (is_beta_scalar) {
                        val = 1.0f;
                    } else if (is_norm) {
                        val = 0.9f + 0.2f * (static_cast<float>(rng() & 255u) / 255.0f);
                    } else {
                        val = (static_cast<float>(static_cast<int>(rng() % 201) - 100)) * 0.0005f;
                    }
                    put_u16(bf.bytes, base + static_cast<size_t>(k * 2), suzu::refiner_ops::f32_to_fp16(val));
                }
            }
        } else {
            const uint64_t groups = numel / 128;
            const uint16_t sc = fill_random ? small_scale : kFp16One;
            for (uint64_t g = 0; g < groups; ++g) {
                put_u16(bf.bytes, base + static_cast<size_t>(g * 2), sc);
            }
            if (fill_random) {
                const size_t q_off = base + static_cast<size_t>(groups * 2);
                const size_t q_bytes = specs[i].dtype == Suzuw::DType::kQ8G128
                                           ? static_cast<size_t>(numel)
                                           : static_cast<size_t>(numel / 2);
                for (size_t j = 0; j < q_bytes; ++j) {
                    bf.bytes[q_off + j] = static_cast<uint8_t>(rng() & 0xFFu);
                }
            }
        }
    }

    if (!fill_random) {
        const size_t p = static_cast<size_t>(data_offset + offsets[1]);
        put_u16(bf.bytes, p + 0, 0x3C00u);  // 1.0
        put_u16(bf.bytes, p + 2, 0xC000u);  // -2.0
        put_u16(bf.bytes, p + 4, 0x0000u);  // 0.0
        put_u16(bf.bytes, p + 6, 0x0400u);  // 2^-14
        put_u16(bf.bytes, p + 8, 0x0001u);  // 2^-24 (subnormal)

        if (arch == Suzuw::Arch::kArch1 && profile == Suzuw::Profile::kPack4) {
            const size_t base = static_cast<size_t>(data_offset + offsets[4]);
            const uint64_t numel = 192ull * 192ull * 8ull;
            const size_t q_off = base + static_cast<size_t>((numel / 128) * 2);
            bf.bytes[q_off + 0] = 0xF9;
            bf.bytes[q_off + 1] = 0x10;
            bf.bytes[q_off + 2] = 0x07;
            bf.bytes[q_off + 3] = 0x20;
        }
    }

    resign(bf.bytes);
    return bf;
}

void write_bytes(const fs::path & p, const std::vector<uint8_t> & data) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    check(f.good(), "write test file " + p.filename().string());
}

void expect_reject_suzuw(const fs::path & p, const std::vector<uint8_t> & data, const char * label) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!data.empty()) {
        f.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    f.close();
    std::string err;
    auto w = Suzuw::open_path(p.string().c_str(), &err);
    check(w == nullptr && !err.empty(), std::string("suzuw reject: ") + label);
}

void test_suzuw_format(const fs::path & scratch) {
    const fs::path tmp = scratch / "fmt.suzuw";
    auto bf1 = build_synth(Suzuw::Arch::kArch1, Suzuw::Profile::kPack4, false);
    write_bytes(tmp, bf1.bytes);

    FILE * fp = std::fopen(tmp.string().c_str(), "rb");
    check(fp != nullptr, "fopen synth arch1");
    std::string err;
    auto w = Suzuw::open(fp, &err);
    std::fclose(fp);
    check(w != nullptr && w->arch() == Suzuw::Arch::kArch1 && w->tensor_count() == 362 && w->vocab_size() == 8192,
          "open arch1 and keep mapping after fclose");
    check(w && w->token(0) == "<PAD>" && w->token(3) == "<EOS>" && w->token(4) == "t4", "vocab special and normal");

    if (w) {
        std::vector<float> f32(768);
        check(Suzuw::decode_to_f32(*w->tensor(1), f32.data(), f32.size(), &err) &&
                  f32[0] == 1.0f && f32[1] == -2.0f && f32[2] == 0.0f &&
                  f32[3] == std::ldexp(1.0f, -14) && f32[4] == std::ldexp(1.0f, -24),
              "decode fp16 normal and subnormal");
        const auto * blk = w->tensor(4);
        std::vector<float> bf(static_cast<size_t>(blk->numel));
        const float exp8[8] = {-7, -1, 0, 1, 7, 0, 0, 2};
        bool q4_ok = Suzuw::decode_to_f32(*blk, bf.data(), bf.size(), &err);
        for (int i = 0; i < 8; ++i) q4_ok = q4_ok && (bf[i] == exp8[i]);
        check(q4_ok, "decode q4 test vector");
    }

    // load_refiner 必须拒绝 Arch1 与不存在路径
    {
        auto r = suzu::load_refiner(tmp.string(), 2, false, &err);
        check(r == nullptr && !err.empty(), "load_refiner rejects arch1");
        err.clear();
        r = suzu::load_refiner((scratch / "missing.suzuw").string(), 2, false, &err);
        check(r == nullptr && !err.empty(), "load_refiner rejects missing file");
    }

    // 坏包拒绝测试。先解除映射：Windows 不允许改写仍被映射的文件
    w.reset();
    auto mut = [&](auto fn, const char * label, bool do_resign = true) {
        auto bad = bf1.bytes;
        fn(bad);
        if (do_resign) resign(bad);
        expect_reject_suzuw(tmp, bad, label);
    };
    mut([](auto & b) { put_u16(b, 8, 0); put_u16(b, 10, 0); }, "v0.0 version");
    mut([](auto & b) { b[0] = 'X'; }, "bad magic", false);
    mut([](auto & b) { put_u16(b, 8, 2); }, "unknown major");
    mut([](auto & b) { put_u16(b, 10, 1); }, "unknown minor");
    mut([](auto & b) { put_u16(b, 12, 99); }, "unknown arch");
    mut([](auto & b) { put_u16(b, 14, 9); }, "unknown profile");
    mut([](auto & b) { put_u32(b, 16, 1); }, "nonzero flags");
    mut([](auto & b) { put_u32(b, 116, 32); }, "bad alignment");
    mut([](auto & b) { put_u64(b, 120, 1); }, "nonzero section reserved");
    expect_reject_suzuw(tmp, {}, "empty file");
    expect_reject_suzuw(tmp, std::vector<uint8_t>(bf1.bytes.begin(), bf1.bytes.begin() + 63), "truncated 63");
    expect_reject_suzuw(tmp, std::vector<uint8_t>(bf1.bytes.begin(), bf1.bytes.end() - 1), "truncated -1");
    mut([](auto & b) { b.push_back(0); }, "trailing byte", false);
    mut([&](auto & b) { b[bf1.data_offset + 17] ^= 0x01; }, "checksum bitflip", false);
    mut([&](auto & b) { put_u64(b, bf1.table_offset + 24, 0xFFFFFFFFFFFFFFC0ull); }, "u64 offset overflow");
    mut([&](auto & b) { put_u64(b, bf1.table_offset + 40 + 24, 32); }, "misaligned tensor");
    mut([&](auto & b) { put_u64(b, bf1.table_offset + 40 + 24, 0); }, "overlapping tensor");
    mut([&](auto & b) { b[bf1.table_offset - 1] = 0xAA; }, "nonzero vocab padding");
    mut([&](auto & b) { put_u32(b, bf1.table_offset, 999); }, "wrong tensor_id");
    mut([&](auto & b) { b[bf1.vocab_offset + 8193 * 4 + 1] = 'B'; }, "bad special token");
    mut([&](auto & b) { b[bf1.vocab_offset + 8193 * 4 + 20] = 0xFF; }, "invalid utf8 vocab");
    mut([&](auto & b) { put_u32(b, bf1.vocab_offset + 5 * 4, 20); }, "empty vocab token");
    for (uint16_t bs : {uint16_t(0x0000u), uint16_t(0x8000u), uint16_t(0xBC00u), uint16_t(0x7E00u), uint16_t(0x7C00u)}) {
        mut([&](auto & b) { put_u16(b, bf1.data_offset, bs); }, "invalid scale");
    }
    for (uint16_t bf_val : {uint16_t(0x7E00u), uint16_t(0xFC00u)}) {
        mut([&](auto & b) { put_u16(b, bf1.data_offset + bf1.tensor_offsets[1], bf_val); }, "nonfinite fp16");
    }
}

double max_diff(const std::vector<double> & a, const std::vector<double> & b) {
    if (a.size() != b.size()) return 1e9;
    double d = 0.0;
    for (size_t i = 0; i < a.size(); ++i) d = std::max(d, std::fabs(a[i] - b[i]));
    return d;
}

int argmax(const std::vector<double> & v) {
    return static_cast<int>(std::max_element(v.begin(), v.end()) - v.begin());
}

void test_refiner_engine(const fs::path & scratch) {
    const fs::path wpath = scratch / "synth_arch2.suzuw";
    auto bf = build_synth(Suzuw::Arch::kArch2, Suzuw::Profile::kPack8, true, 318);
    write_bytes(wpath, bf.bytes);

    std::string err;
    auto a = suzu::load_refiner(wpath.string(), 4, false, &err);
    check(a != nullptr, "load_refiner synth arch2 (first unpack): " + err);
    auto b = suzu::load_refiner(wpath.string(), 4, false, &err);
    check(b != nullptr, "load_refiner synth arch2 (second/cache hit): " + err);
    if (!a || !b) return;

    // 词表查找
    check(a->id("t4") == 4 && a->id("t8191") == 8191 && a->id("missing_tok") == Refiner::kUnknown &&
              a->id("") == Refiner::kUnknown,
          "vocab lookup");

    // 初始状态与边界
    check(a->size() == 0 && a->undoable() == 0 && a->rewind(0) && !a->rewind(1) && !a->rewind(-1),
          "initial state and rewind bounds");
    {
        std::vector<double> out;
        check(!a->score({}, {{4, 5}}, &out) && out.size() == 1 && out[0] == -1e9,
              "empty context with candidates returns false");
        check(a->score({}, {}, nullptr), "empty ids and empty words succeeds");
    }

    // 准备 80 字上下文（跨 fold 边界）和 8 个候选
    std::mt19937 rng(31801);
    std::vector<int> ctx = {Refiner::kStart};
    for (int i = 0; i < 80; ++i) ctx.push_back(4 + static_cast<int>(rng() % 8000));
    std::vector<std::vector<int>> words;
    for (int i = 0; i < 8; ++i) {
        std::vector<int> w;
        for (int j = 0; j <= (i % 4); ++j) w.push_back(4 + static_cast<int>(rng() % 8000));
        words.push_back(std::move(w));
    }

    {
        // 已有上文，8 × 12 个非末字加根节点，输出层恰好需要 97 行。
        std::vector<std::vector<int>> full;
        for (int i = 0; i < 8; ++i) full.emplace_back(13, 10 + i);
        std::vector<double> got, expected;
        check(a->score({Refiner::kStart}, {}, nullptr) && a->score({}, full, &got) &&
              got.size() == 8 && std::all_of(got.begin(), got.end(), [](double x) {
                  return std::isfinite(x) && x < 0 && x > -1e9;
              }), "full prefix batch plus root");
        const std::vector<std::vector<int>> mixed{{10, 11}, {17, 22}, {43}, {66, 17, 43}, {17, 22}};
        check(b->score({Refiner::kStart}, mixed, &expected) && a->score({}, mixed, &got) &&
              got == expected, "evicted, cached, shared and fresh prefixes");
        const std::vector<std::vector<int>> changed{{10, 33}, {17, 44}, {66, 17, 55}, {99}};
        std::atomic<uint64_t> beats{0};
        a->set_abort(nullptr, &beats);
        b->clear();
        check(b->score({Refiner::kStart}, changed, &expected) && a->score({}, changed, &got) &&
              beats == 1 && got == expected, "only last tokens changed: no forward pass");
        a->set_abort(nullptr, nullptr);
        b->clear();
        check(a->score({18}, changed, &got) && b->score({Refiner::kStart, 18}, changed, &expected) &&
              got == expected, "append invalidates prefix scores");
        b->clear();
        check(a->rewind(1) && a->score({}, changed, &got) && b->score({Refiner::kStart}, changed, &expected) &&
              got == expected, "rewind invalidates prefix scores");
        a->clear();
        b->clear();
    }

    {
        using Words = std::vector<std::vector<int>>;
        const Words first{{5, 8, 19}, {5, 9, 20}, {7, 11, 22}};
        const Words more{{5, 9, 31, 32}, {7, 11, 33, 34}, {5, 8, 42, 43}};
        const Words probe{{7, 12, 21}, {8, 11}, {5, 9, 20}};
        std::vector<double> got, expected;
        const std::vector<int> seed{Refiner::kStart, 4, 6};
        check(a->score(seed, first, &got) && a->score({}, more, &got) &&
              b->score(seed, more, &expected) && got == expected &&
              a->size() == 3 && a->undoable() == 3, "extend multiple branches without committing them");
        std::atomic<uint64_t> beats{0};
        a->set_abort(nullptr, &beats);
        check(a->score({5, 9, 31}, {}, nullptr) && beats == 1 &&
              a->size() == 6 && a->undoable() == 6, "commit non-contiguous cached path without decoding");
        a->set_abort(nullptr, nullptr);
        b->clear();
        check(a->score({}, probe, &got) && b->score({Refiner::kStart, 4, 6, 5, 9, 31}, probe, &expected) &&
              got == expected, "committed path matches fresh context");
        b->clear();
        check(a->rewind(3) && a->score({}, first, &got) && b->score(seed, first, &expected) &&
              got == expected, "undo after branch commit");
        b->clear();
        check(a->score({7, 11, 29}, more, &got) &&
              b->score({Refiner::kStart, 4, 6, 7, 11, 29}, more, &expected) &&
              got == expected, "commit partial branch and score in one call");
        a->clear();
        b->clear();
        const std::vector<int> near_full(63, 7);
        check(a->score(near_full, first, &got) && a->score({5, 8}, probe, &got) &&
              b->score(near_full, {}, nullptr) && b->score({5, 8}, probe, &expected) &&
              got == expected && a->undoable() == b->undoable(), "fold before accepting a long path");
        Words big(2, std::vector<int>(97, 5));
        big[1][0] = 7;
        b->clear();
        check(a->score({}, big, &got) && b->score(near_full, {}, nullptr) &&
              b->score({5, 8}, {}, nullptr) && b->score({}, big, &expected) &&
              got == expected && got[0] > -1e9 && got[1] > -1e9, "full batches after smaller cached requests");
        a->clear();
        b->clear();
    }

    // 1. 整段读入 vs 逐字读入
    std::vector<double> ref_scores, step_scores;
    check(a->score(ctx, words, &ref_scores) && ref_scores.size() == words.size(), "chunked score");
    bool all_finite = true;
    for (double v : ref_scores) all_finite = all_finite && std::isfinite(v) && v < 0.0;
    check(all_finite, "scores are finite negative log-probs");
    check(a->size() == static_cast<long>(ctx.size()) && a->undoable() >= 32,
          "size and undoable >= 32 after 81 tokens");

    for (int tok : ctx) {
        check(b->score({tok}, {}, nullptr), "one-by-one append");
        if (g_fail) break;
    }
    check(b->score({}, words, &step_scores), "score after one-by-one");
    const double diff_step = max_diff(ref_scores, step_scores);
    check(argmax(ref_scores) == argmax(step_scores) && diff_step < 0.05,
          "one-by-one vs chunked: max diff " + std::to_string(diff_step));

    // 2. 候选隔离（反复打分不改记忆）
    {
        const long sz0 = a->size();
        const int u0 = a->undoable();
        bool iso_ok = true;
        for (int rep = 0; rep < 4; ++rep) {
            std::vector<double> z;
            if (!a->score({}, words, &z) || max_diff(z, ref_scores) > 1e-5) iso_ok = false;
        }
        check(iso_ok && a->size() == sz0 && a->undoable() == u0, "candidate isolation");
    }

    // 3. 无效候选（空 / kUnknown / 特殊编号）记 -1e9
    {
        std::vector<std::vector<int>> mixed = {{}, {Refiner::kUnknown}, {4, Refiner::kUnknown}, {Refiner::kStart}, words[0]};
        std::vector<double> m_out;
        check(a->score({}, mixed, &m_out) && m_out.size() == 5 &&
                  m_out[0] == -1e9 && m_out[1] == -1e9 && m_out[2] == -1e9 && m_out[3] == -1e9 &&
                  std::fabs(m_out[4] - ref_scores[0]) < 1e-5,
              "invalid candidates scored -1e9");
    }

    // 4. 读入再退回（1, 5, 20, 32 个字）
    for (int n : {1, 5, 20, 32}) {
        std::vector<int> junk;
        for (int i = 0; i < n; ++i) junk.push_back(4 + static_cast<int>(rng() % 8000));
        check(a->score(junk, {}, nullptr), "append junk");
        check(a->undoable() >= n && a->rewind(n), "rewind " + std::to_string(n));
        std::vector<double> after_rw;
        check(a->score({}, words, &after_rw), "score after rewind");
        const double d = max_diff(after_rw, ref_scores);
        check(argmax(after_rw) == argmax(ref_scores) && d < 0.05,
              "rewind " + std::to_string(n) + " parity: max diff " + std::to_string(d));
    }

    // 5. 记忆不足 32 个时可全部退回
    {
        b->clear();
        std::vector<int> short_ctx(ctx.begin(), ctx.begin() + 12);
        check(b->score(short_ctx, {}, nullptr) && b->undoable() == 12 && b->rewind(12) &&
                  b->size() == 0 && b->undoable() == 0,
              "rewind all when size < 32");
    }

    // 6. maintain() 不改变分数且保持 undoable >= 32
    {
        a->maintain();
        std::vector<double> m_scores;
        check(a->undoable() >= 32 && a->score({}, words, &m_scores) && max_diff(m_scores, ref_scores) < 0.05,
              "maintain preserves scores and undoable >= 32");
    }

    // 7. 存档与恢复 + 跨实例快照拒绝
    {
        auto snap = a->save();
        check(snap != nullptr, "save snapshot");
        check(!b->load(*snap), "load rejects snapshot from another instance");
        // 修改 a 的记忆再恢复
        check(a->score({4, 5, 6, 7}, {}, nullptr), "mutate after save");
        check(a->load(*snap), "load snapshot on owner");
        std::vector<double> loaded_scores;
        check(a->score({}, words, &loaded_scores) && argmax(loaded_scores) == argmax(ref_scores) &&
                  max_diff(loaded_scores, ref_scores) < 0.05,
              "snapshot restore parity: max diff " + std::to_string(max_diff(loaded_scores, ref_scores)));
    }

    // 8. set_abort 与 beats
    {
        std::atomic<bool> flag{false};
        std::atomic<uint64_t> beats{0};
        a->set_abort(&flag, &beats);
        std::vector<double> z;
        check(a->score({}, words, &z) && beats.load() > 0, "beats increments on normal score");
        flag.store(true);
        check(!a->score({4, 5}, words, &z), "abort flag stops score");
        flag.store(false);
        a->clear();
        check(a->score(ctx, words, &z) && max_diff(z, ref_scores) < 0.05, "recover after abort + clear");
        a->set_abort(nullptr, nullptr);
    }

    // 9. 同时验证 Pack4 与 Full16 两种精度档位能正常加载与推理
    for (auto prof : {Suzuw::Profile::kPack4, Suzuw::Profile::kFull16}) {
        const fs::path p = scratch / (prof == Suzuw::Profile::kPack4 ? "p4.suzuw" : "p16.suzuw");
        auto pbf = build_synth(Suzuw::Arch::kArch2, prof, true, 999);
        write_bytes(p, pbf.bytes);
        auto r = suzu::load_refiner(p.string(), 2, false, &err);
        std::vector<double> out;
        check(r != nullptr && r->score({Refiner::kStart, 4, 5}, {{6, 7}}, &out) &&
                  out.size() == 1 && std::isfinite(out[0]),
              std::string("load and score profile ") + (prof == Suzuw::Profile::kPack4 ? "Pack4" : "Full16"));
    }
}

#if SUZU_REFINER_HAS_AVX2
// AVX2 算子与通用写法逐位相同
void test_x86_ops() {
    using S = suzu::refiner_ops::ScalarOps;
    using A = suzu::refiner_ops::Avx2Ops;
    if (!suzu::nn::find_kernels("avx2")) { std::printf("skip  no avx2\n"); return; }
    std::mt19937 rng(4242);
    std::normal_distribution<float> nd(0.0f, 3.0f);
    const auto rnd = [&](size_t n) { std::vector<float> v(n); for (float & x : v) x = nd(rng); return v; };
    const auto same = [](const std::vector<float> & a, const std::vector<float> & b) {
        return std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
    };
    bool ok[8] = {true, true, true, true, true, true, true, true};
    for (int rep = 0; rep < 20; ++rep) {
        auto a = rnd(768), b = rnd(768), w = rnd(768), c = rnd(768);
        a[0] = 200.0f; a[1] = -200.0f; a[2] = 0.0f;   // 指数的截断两端
        for (int n : {64, 768, 77}) {
            const float x = S::dot(a.data(), b.data(), n), y = A::dot(a.data(), b.data(), n);
            ok[0] = ok[0] && std::memcmp(&x, &y, sizeof x) == 0;
        }
        auto y1 = b, y2 = b;
        S::axpy(y1.data(), a.data(), 0.37f, 768); A::axpy(y2.data(), a.data(), 0.37f, 768);
        ok[1] = ok[1] && same(y1, y2);
        for (const float * nw : {(const float *)nullptr, (const float *)w.data()}) {
            S::rms_norm(a.data(), nw, 768, 1e-6f, y1.data()); A::rms_norm(a.data(), nw, 768, 1e-6f, y2.data());
            ok[2] = ok[2] && same(y1, y2);
        }
        const float * src[4] = {a.data(), b.data(), c.data(), w.data()}, * ws[4] = {w.data(), a.data(), b.data(), c.data()};
        for (int taps = 1; taps <= 4; ++taps) {
            S::conv_silu(src, ws, taps, c.data(), 768, y1.data()); A::conv_silu(src, ws, taps, c.data(), 768, y2.data());
            ok[3] = ok[3] && same(y1, y2);
        }
        S::silu_mul(a.data(), b.data(), 768, y1.data()); A::silu_mul(a.data(), b.data(), 768, y2.data());
        ok[4] = ok[4] && same(y1, y2);
        y1 = b; y2 = b;
        S::mul_silu_inplace(y1.data(), a.data(), 768); A::mul_silu_inplace(y2.data(), a.data(), 768);
        ok[4] = ok[4] && same(y1, y2);
        auto m1 = rnd(64 * 64), m2 = m1;
        y1 = b; y2 = b;
        auto r1 = a, r2 = a;
        S::readout_pair(r1.data(), y1.data(), m1.data(), b.data(), a.data(), -0.3f, 0.7f);
        A::readout_pair(r2.data(), y2.data(), m1.data(), b.data(), a.data(), -0.3f, 0.7f);
        ok[5] = ok[5] && same(y1, y2) && same(r1, r2);
        S::fold_rank1(m1.data(), a.data(), b.data(), 0.93f); A::fold_rank1(m2.data(), a.data(), b.data(), 0.93f);
        ok[6] = ok[6] && same(m1, m2);
        const auto z = rnd(8), g1 = rnd(8 * 256), g2 = rnd(16 * 256);
        std::vector<float> o1(16), o2(16);
        S::expand_tile(z.data(), g1.data(), g2.data(), 1.3f, o1.data()); A::expand_tile(z.data(), g1.data(), g2.data(), 1.3f, o2.data());
        ok[7] = ok[7] && same(o1, o2);
    }
    const char * names[8] = {"dot", "axpy", "rms_norm", "conv_silu", "silu_mul", "readout", "fold_rank1", "expand_tile"};
    for (int i = 0; i < 8; ++i) check(ok[i], std::string("avx2 matches scalar: ") + names[i]);
}
#endif

void set_env(const char * value) {
#if defined(_WIN32)
    _putenv_s("SUZU_GPU", value ? value : "");
#else
    if (value) setenv("SUZU_GPU", value, 1); else unsetenv("SUZU_GPU");
#endif
}

// 显卡与 CPU 做同样的一串操作，分数逐位相同。mode 见 SUZU_GPU；fail 时第三次计算出错，清空后改在 CPU 上算
void test_gpu(const std::string & path, const char * mode) {
    std::string err;
    set_env(nullptr);
    auto c = suzu::load_refiner(path, 4, false, &err);
    set_env(mode);
    auto g = suzu::load_refiner(path, 4, false, &err);
    set_env(nullptr);
    check(c && g, std::string("gpu ") + mode + ": load " + err);
    if (!c || !g) return;
    std::mt19937 rng(77);
    const auto pick = [&](int n) { std::vector<int> v; for (int i = 0; i < n; ++i) v.push_back(4 + static_cast<int>(rng() % 8000)); return v; };
    double worst = 0;
    int compared = 0, failed = 0;
    std::unique_ptr<Refiner::Snapshot> sc, sg;
    std::vector<int> all{Refiner::kStart};
    c->score(all, {}, nullptr);
    if (!g->score(all, {}, nullptr)) ++failed;
    for (int t = 0; t < 120; ++t) {
        const int op = static_cast<int>(rng() % 10);
        if (op == 0 && c->undoable() > 3) { c->rewind(3); g->rewind(3); }
        if (op == 1) { c->maintain(); g->maintain(); }
        if (op == 2) { sc = c->save(); sg = g->save(); }
        if (op == 3 && sc && sg) { c->load(*sc); g->load(*sg); }
        if (op == 4 && t > 60) { c->clear(); g->clear(); }
        const auto ids = pick(c->size() == 0 ? 2 : static_cast<int>(rng() % (op == 5 ? 50 : 4)));
        std::vector<std::vector<int>> words;
        for (int i = 0; i < 8; ++i) words.push_back(pick(1 + static_cast<int>(rng() % 6)));
        words[1].assign(words[0].begin(), words[0].begin() + 1);   // 有共同的开头
        words[1].push_back(9);
        std::vector<double> a, b;
        c->score(ids, words, &a);
        if (!g->score(ids, words, &b)) {
            ++failed;
            c->clear(); g->clear(); sc.reset(); sg.reset();
            continue;
        }
        worst = std::max(worst, max_diff(a, b));
        ++compared;
    }
    const bool fail = std::string(mode) == "fail";
    check(worst == 0 && failed == (fail ? 1 : 0) && compared + failed >= 119,
          std::string("gpu ") + mode + " matches cpu: max diff " + std::to_string(worst) + ", failed " + std::to_string(failed) + ", " + g->gpu_note());
}

}  // namespace

int main(int argc, char ** argv) {
    const fs::path scratch = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "suzu_refiner_test";
    std::error_code ec;
    fs::remove_all(scratch, ec);
    fs::create_directories(scratch, ec);

    std::printf("kernel: %s\n", suzu::nn::best_kernels().name);
#if SUZU_REFINER_HAS_AVX2
    test_x86_ops();
#endif
    test_suzuw_format(scratch);
    test_refiner_engine(scratch);
    if (suzu::infer::gpu_available()) {
        const std::string weights = argc > 2 ? argv[2] : (scratch / "synth_arch2.suzuw").string();
        for (const char * mode : {"0", "swap", "fail"}) test_gpu(weights, mode);
    }

    fs::remove_all(scratch, ec);
    if (g_fail) {
        std::printf("FAILED: %d checks\n", g_fail);
        return 1;
    }
    std::printf("ALL PASSED\n");
    return 0;
}
