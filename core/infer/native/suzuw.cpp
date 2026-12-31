#include "infer/native/suzuw.h"

#include <cstring>
#include <limits>
#include <new>
#include <unordered_set>

#include "infer/sha256.h"

namespace suzu::nn {

namespace {

constexpr uint8_t kMagic[8] = {'S', 'U', 'Z', 'U', 'W', '\0', '\r', '\n'};
constexpr size_t kMainHeaderSize = 64;
constexpr size_t kSectionHeaderSize = 64;
constexpr size_t kEntrySize = 40;

uint16_t read_u16(const uint8_t * p) {
    uint16_t v = 0;
    std::memcpy(&v, p, sizeof v);
    return v;
}

uint32_t read_u32(const uint8_t * p) {
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof v);
    return v;
}

uint64_t read_u64(const uint8_t * p) {
    uint64_t v = 0;
    std::memcpy(&v, p, sizeof v);
    return v;
}

bool align64(uint64_t v, uint64_t & out) {
    if (v > std::numeric_limits<uint64_t>::max() - 63ull) return false;
    out = (v + 63ull) & ~63ull;
    return true;
}

bool add_u64(uint64_t a, uint64_t b, uint64_t & out) {
    if (a > std::numeric_limits<uint64_t>::max() - b) return false;
    out = a + b;
    return true;
}

bool mul_u64(uint64_t a, uint64_t b, uint64_t & out) {
    if (a != 0 && b > std::numeric_limits<uint64_t>::max() / a) return false;
    out = a * b;
    return true;
}

bool is_all_zero(const uint8_t * p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != 0) return false;
    }
    return true;
}

bool is_valid_utf8(const char * s, size_t n) {
    const auto * p = reinterpret_cast<const uint8_t *>(s);
    size_t i = 0;
    while (i < n) {
        const uint8_t c = p[i];
        if (c < 0x80) {
            ++i;
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 >= n) return false;
            const uint8_t c1 = p[i + 1];
            if ((c1 & 0xC0) != 0x80) return false;
            const uint32_t cp = (static_cast<uint32_t>(c & 0x1F) << 6) | (c1 & 0x3F);
            if (cp < 0x80) return false;
            i += 2;
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 >= n) return false;
            const uint8_t c1 = p[i + 1], c2 = p[i + 2];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
            const uint32_t cp = (static_cast<uint32_t>(c & 0x0F) << 12) |
                                (static_cast<uint32_t>(c1 & 0x3F) << 6) | (c2 & 0x3F);
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
            i += 3;
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 >= n) return false;
            const uint8_t c1 = p[i + 1], c2 = p[i + 2], c3 = p[i + 3];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return false;
            const uint32_t cp = (static_cast<uint32_t>(c & 0x07) << 18) |
                                (static_cast<uint32_t>(c1 & 0x3F) << 12) |
                                (static_cast<uint32_t>(c2 & 0x3F) << 6) | (c3 & 0x3F);
            if (cp < 0x10000 || cp > 0x10FFFF) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

bool fp16_is_finite(uint16_t h) {
    return (h & 0x7C00u) != 0x7C00u;
}

bool fp16_is_positive_finite(uint16_t h) {
    return (h & 0x8000u) == 0 && (h & 0x7FFFu) != 0 && (h & 0x7C00u) != 0x7C00u;
}

bool storage_bytes(uint64_t numel, Suzuw::DType dtype, uint64_t & out) {
    switch (dtype) {
        case Suzuw::DType::kFp16:
            return mul_u64(numel, 2ull, out);
        case Suzuw::DType::kQ8G128: {
            if (numel == 0 || (numel % Suzuw::kGroupSize) != 0) return false;
            const uint64_t scales = (numel / Suzuw::kGroupSize) * 2ull;
            return add_u64(scales, numel, out);
        }
        case Suzuw::DType::kQ4G128: {
            if (numel == 0 || (numel % Suzuw::kGroupSize) != 0) return false;
            const uint64_t scales = (numel / Suzuw::kGroupSize) * 2ull;
            return add_u64(scales, numel / 2ull, out);
        }
    }
    return false;
}

struct ExpectedTensor {
    Suzuw::DType dtype;
    uint8_t ndim;
    uint32_t shape[4];
};

std::vector<ExpectedTensor> expected_schema(Suzuw::Arch arch, Suzuw::Profile profile) {
    const Suzuw::DType block_dt =
        profile == Suzuw::Profile::kPack4 ? Suzuw::DType::kQ4G128 :
        profile == Suzuw::Profile::kPack8 ? Suzuw::DType::kQ8G128 :
                                            Suzuw::DType::kFp16;
    const Suzuw::DType emb_dt =
        profile == Suzuw::Profile::kFull16 ? Suzuw::DType::kFp16 : Suzuw::DType::kQ8G128;

    std::vector<ExpectedTensor> out;
    out.reserve(arch == Suzuw::Arch::kArch1 ? 362 : 350);

    auto push1 = [&](Suzuw::DType dt, uint32_t d0) {
        out.push_back({dt, 1, {d0, 0, 0, 0}});
    };
    auto push2 = [&](Suzuw::DType dt, uint32_t d0, uint32_t d1) {
        out.push_back({dt, 2, {d0, d1, 0, 0}});
    };
    auto push3 = [&](Suzuw::DType dt, uint32_t d0, uint32_t d1, uint32_t d2) {
        out.push_back({dt, 3, {d0, d1, d2, 0}});
    };
    auto push_mat = [&](uint32_t out_dim, uint32_t in_dim) {
        push3(block_dt, out_dim / 4u, in_dim / 4u, 8u);
        push2(Suzuw::DType::kFp16, 256u, 8u);
        push2(Suzuw::DType::kFp16, 16u, 256u);
        push1(Suzuw::DType::kFp16, 1u);
    };

    push2(emb_dt, 8192u, 768u);
    push1(Suzuw::DType::kFp16, 768u);

    for (int layer = 0; layer < 12; ++layer) {
        push1(Suzuw::DType::kFp16, 768u);
        push1(Suzuw::DType::kFp16, 768u);
        if (arch == Suzuw::Arch::kArch1) {
            push_mat(768u, 768u);
            push_mat(768u, 768u);
            push_mat(768u, 768u);
            push_mat(768u, 768u);
            push_mat(2048u, 768u);
            push_mat(2048u, 768u);
            push_mat(768u, 2048u);
        } else {
            push1(Suzuw::DType::kFp16, 64u);
            for (int c = 0; c < 3; ++c) {
                push3(Suzuw::DType::kFp16, 768u, 1u, 4u);
                push1(Suzuw::DType::kFp16, 768u);
            }
            for (int p = 0; p < 2; ++p) {
                push2(Suzuw::DType::kFp16, 12u, 768u);
                push1(Suzuw::DType::kFp16, 12u);
            }
            push_mat(3072u, 768u);
            push_mat(768u, 768u);
            push_mat(4096u, 768u);
            push_mat(768u, 2048u);
        }
    }
    return out;
}

}  // namespace

float Suzuw::fp16_to_f32(uint16_t h) {
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    const uint32_t exp = (h >> 10) & 0x1Fu;
    const uint32_t mant = h & 0x03FFu;
    uint32_t bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            uint32_t m = mant;
            int32_t e = -14;
            while ((m & 0x0400u) == 0) {
                m <<= 1;
                --e;
            }
            m &= 0x03FFu;
            bits = sign | (static_cast<uint32_t>(e + 127) << 23) | (m << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof out);
    return out;
}

bool Suzuw::decode_to_f32(const TensorView & view, float * out, size_t out_count, std::string * err) {
    auto fail = [&](const char * why) {
        if (err) *err = std::string("suzuw decode: ") + why;
        return false;
    };
    if (!view.data) return fail("null tensor data");
    if (!out || out_count != static_cast<size_t>(view.numel)) return fail("output buffer size mismatch");

    if (view.dtype == DType::kFp16) {
        for (size_t i = 0; i < out_count; ++i) {
            const uint16_t h = read_u16(view.data + i * 2);
            if (!fp16_is_finite(h)) return fail("nonfinite fp16");
            out[i] = fp16_to_f32(h);
        }
        return true;
    }

    const size_t groups = view.group_count();
    const uint8_t * s_ptr = view.scales();
    const uint8_t * q_ptr = view.quantized();
    if (view.dtype == DType::kQ8G128) {
        for (size_t g = 0; g < groups; ++g) {
            const uint16_t sh = read_u16(s_ptr + g * 2);
            if (!fp16_is_positive_finite(sh)) return fail("invalid scale");
            const float s = fp16_to_f32(sh);
            const size_t base = g * kGroupSize;
            for (size_t j = 0; j < kGroupSize; ++j) {
                const int8_t q = static_cast<int8_t>(q_ptr[base + j]);
                out[base + j] = static_cast<float>(q) * s;
            }
        }
        return true;
    }

    if (view.dtype == DType::kQ4G128) {
        for (size_t g = 0; g < groups; ++g) {
            const uint16_t sh = read_u16(s_ptr + g * 2);
            if (!fp16_is_positive_finite(sh)) return fail("invalid scale");
            const float s = fp16_to_f32(sh);
            const size_t base = g * kGroupSize;
            const uint8_t * packed = q_ptr + g * (kGroupSize / 2);
            for (size_t j = 0; j < kGroupSize / 2; ++j) {
                const uint8_t b = packed[j];
                const int8_t lo = static_cast<int8_t>((b & 0x0Fu) << 4) >> 4;
                const int8_t hi = static_cast<int8_t>(b) >> 4;
                out[base + j * 2] = static_cast<float>(lo) * s;
                out[base + j * 2 + 1] = static_cast<float>(hi) * s;
            }
        }
        return true;
    }

    return fail("unknown dtype");
}

std::string_view Suzuw::token(uint32_t id) const {
    if (id >= vocab_size()) return {};
    const uint32_t a = vocab_offsets_[id];
    const uint32_t b = vocab_offsets_[id + 1];
    return std::string_view(vocab_strings_ + a, b - a);
}

std::unique_ptr<Suzuw> Suzuw::open(FILE * file, std::string * err) {
    try {
        std::unique_ptr<Suzuw> w(new Suzuw());
        if (!MappedFile::open(file, w->mapping_, err)) return nullptr;
        if (!w->parse(err)) return nullptr;
        return w;
    } catch (const std::bad_alloc &) {
        if (err) *err = "out of memory";
        return nullptr;
    }
}

std::unique_ptr<Suzuw> Suzuw::open_path(const char * path, std::string * err) {
    try {
        std::unique_ptr<Suzuw> w(new Suzuw());
        if (!MappedFile::open_path(path, w->mapping_, err)) return nullptr;
        if (!w->parse(err)) return nullptr;
        return w;
    } catch (const std::bad_alloc &) {
        if (err) *err = "out of memory";
        return nullptr;
    }
}

bool Suzuw::parse(std::string * err) {
    auto fail = [&](const std::string & why) {
        if (err) *err = "bad suzuw: " + why;
        return false;
    };

    const uint8_t * base = mapping_.data();
    const uint64_t total_size = static_cast<uint64_t>(mapping_.size());
    if (total_size < kMainHeaderSize + kSectionHeaderSize || total_size > kMaxFileSize) {
        return fail("file size out of bounds");
    }
    if (std::memcmp(base, kMagic, sizeof kMagic) != 0) {
        return fail("invalid magic");
    }

    major_ = read_u16(base + 8);
    minor_ = read_u16(base + 10);
    if (major_ != kFormatMajor || minor_ != kFormatMinor) {
        return fail("unsupported format version");
    }

    const uint16_t raw_arch = read_u16(base + 12);
    if (raw_arch != static_cast<uint16_t>(Arch::kArch1) &&
        raw_arch != static_cast<uint16_t>(Arch::kArch2)) {
        return fail("unknown arch_id");
    }
    arch_ = static_cast<Arch>(raw_arch);

    const uint16_t raw_profile = read_u16(base + 14);
    if (raw_profile != static_cast<uint16_t>(Profile::kPack4) &&
        raw_profile != static_cast<uint16_t>(Profile::kPack8) &&
        raw_profile != static_cast<uint16_t>(Profile::kFull16)) {
        return fail("unknown profile_id");
    }
    profile_ = static_cast<Profile>(raw_profile);

    const uint32_t flags = read_u32(base + 16);
    if (flags != 0) return fail("nonzero flags");

    const uint32_t tensor_count = read_u32(base + 20);
    const uint64_t header_file_size = read_u64(base + 24);
    if (header_file_size != total_size) return fail("file_size mismatch");

    // 校验 SHA-256：覆盖 [0, 32) 和 [64, EOF)
    uint8_t digest[32];
    Sha256 sha;
    sha.update(base, 32);
    sha.update(base + kMainHeaderSize, static_cast<size_t>(total_size - kMainHeaderSize));
    sha.final(digest);
    if (std::memcmp(digest, base + 32, 32) != 0) {
        return fail("checksum mismatch");
    }
    std::memcpy(sha256_.data(), digest, 32);

    // 解析区段头 [64, 128)
    const uint8_t * sec = base + kMainHeaderSize;
    const uint64_t vocab_offset = read_u64(sec + 0);
    const uint64_t vocab_bytes = read_u64(sec + 8);
    const uint64_t table_offset = read_u64(sec + 16);
    const uint64_t table_bytes = read_u64(sec + 24);
    const uint64_t data_offset = read_u64(sec + 32);
    const uint64_t data_bytes = read_u64(sec + 40);
    const uint32_t vocab_count = read_u32(sec + 48);
    const uint32_t alignment = read_u32(sec + 52);
    const uint64_t reserved = read_u64(sec + 56);

    if (alignment != kAlignment || reserved != 0) return fail("invalid section header");
    if (vocab_count != kVocabCount) return fail("invalid vocab_count");
    if (vocab_offset != kMainHeaderSize + kSectionHeaderSize) return fail("invalid vocab_offset");

    uint64_t vocab_end = 0, exp_table_off = 0, table_end = 0, exp_data_off = 0, data_end = 0;
    if (!add_u64(vocab_offset, vocab_bytes, vocab_end) || vocab_end > total_size) return fail("vocab overflow");
    if (!align64(vocab_end, exp_table_off) || table_offset != exp_table_off) return fail("table_offset mismatch");
    if (!add_u64(table_offset, table_bytes, table_end) || table_end > total_size) return fail("table overflow");
    if (!align64(table_end, exp_data_off) || data_offset != exp_data_off) return fail("data_offset mismatch");
    if (!add_u64(data_offset, data_bytes, data_end) || data_end != total_size) return fail("data bounds mismatch");

    if (!is_all_zero(base + vocab_end, static_cast<size_t>(table_offset - vocab_end))) {
        return fail("nonzero vocab padding");
    }
    if (!is_all_zero(base + table_end, static_cast<size_t>(data_offset - table_end))) {
        return fail("nonzero table padding");
    }

    // 校验内嵌词表
    const uint64_t offsets_bytes = (static_cast<uint64_t>(vocab_count) + 1ull) * 4ull;
    if (vocab_bytes < offsets_bytes) return fail("vocab truncated");
    vocab_offsets_.resize(vocab_count + 1);
    for (uint32_t i = 0; i <= vocab_count; ++i) {
        vocab_offsets_[i] = read_u32(base + vocab_offset + static_cast<size_t>(i) * 4);
    }
    const uint64_t str_blob_bytes = vocab_bytes - offsets_bytes;
    if (vocab_offsets_[0] != 0 || vocab_offsets_[vocab_count] != str_blob_bytes) {
        return fail("vocab offsets out of bounds");
    }
    vocab_strings_ = reinterpret_cast<const char *>(base + vocab_offset + offsets_bytes);
    vocab_strings_bytes_ = static_cast<size_t>(str_blob_bytes);

    static constexpr const char * kSpecial[4] = {"<PAD>", "<UNK>", "<BOS>", "<EOS>"};
    std::unordered_set<std::string_view> seen;
    seen.reserve(vocab_count * 2);
    for (uint32_t i = 0; i < vocab_count; ++i) {
        const uint32_t a = vocab_offsets_[i];
        const uint32_t b = vocab_offsets_[i + 1];
        if (a >= b || b > vocab_strings_bytes_) return fail("invalid vocab token bounds");
        std::string_view tok(vocab_strings_ + a, b - a);
        if (!is_valid_utf8(tok.data(), tok.size())) return fail("invalid utf8 in vocab");
        if (i < 4 && tok != kSpecial[i]) return fail("invalid special token");
        if (!seen.insert(tok).second) return fail("duplicate vocab token");
    }

    // 校验数字索引张量表
    const auto schema = expected_schema(arch_, profile_);
    if (tensor_count != schema.size()) return fail("tensor_count mismatch");
    uint64_t exp_table_bytes = 0;
    if (!mul_u64(schema.size(), kEntrySize, exp_table_bytes) || table_bytes != exp_table_bytes) {
        return fail("table_bytes mismatch");
    }

    tensors_.clear();
    tensors_.reserve(schema.size());
    uint64_t cursor = 0;
    const uint8_t * data_base = base + data_offset;

    for (uint32_t i = 0; i < schema.size(); ++i) {
        const uint8_t * ep = base + table_offset + static_cast<size_t>(i) * kEntrySize;
        const uint32_t tid = read_u32(ep + 0);
        const uint8_t raw_dt = ep[4];
        const uint8_t ndim = ep[5];
        const uint16_t entry_res = read_u16(ep + 6);
        uint32_t shape[4] = {
            read_u32(ep + 8), read_u32(ep + 12), read_u32(ep + 16), read_u32(ep + 20)
        };
        const uint64_t rel_off = read_u64(ep + 24);
        const uint64_t nbytes = read_u64(ep + 32);

        const auto & exp = schema[i];
        if (tid != i || entry_res != 0) return fail("invalid tensor_id or reserved");
        if (raw_dt != static_cast<uint8_t>(exp.dtype)) return fail("tensor dtype mismatch");
        if (ndim != exp.ndim || ndim < 1 || ndim > 4) return fail("tensor ndim mismatch");

        uint64_t numel = 1;
        for (int d = 0; d < 4; ++d) {
            if (shape[d] != exp.shape[d]) return fail("tensor shape mismatch");
            if (d < ndim) {
                if (shape[d] == 0 || !mul_u64(numel, shape[d], numel)) {
                    return fail("tensor numel overflow");
                }
            }
        }

        uint64_t exp_bytes = 0;
        if (!storage_bytes(numel, exp.dtype, exp_bytes) || nbytes != exp_bytes) {
            return fail("tensor byte size mismatch");
        }

        uint64_t exp_off = 0;
        if (!align64(cursor, exp_off) || rel_off != exp_off) {
            return fail("tensor misaligned or overlapping");
        }

        uint64_t end_off = 0;
        if (!add_u64(rel_off, nbytes, end_off) || end_off > data_bytes) {
            return fail("tensor out of data bounds");
        }

        if (!is_all_zero(data_base + cursor, static_cast<size_t>(rel_off - cursor))) {
            return fail("nonzero tensor padding");
        }

        const uint8_t * tptr = data_base + rel_off;
        if (exp.dtype == DType::kFp16) {
            for (uint64_t k = 0; k < numel; ++k) {
                if (!fp16_is_finite(read_u16(tptr + k * 2))) {
                    return fail("nonfinite fp16 tensor value");
                }
            }
        } else {
            const uint64_t groups = numel / kGroupSize;
            for (uint64_t g = 0; g < groups; ++g) {
                if (!fp16_is_positive_finite(read_u16(tptr + g * 2))) {
                    return fail("invalid quantized scale");
                }
            }
        }

        TensorView tv;
        tv.id = tid;
        tv.dtype = exp.dtype;
        tv.ndim = ndim;
        for (int d = 0; d < 4; ++d) tv.shape[d] = shape[d];
        tv.numel = numel;
        tv.data_offset = rel_off;
        tv.data = tptr;
        tv.bytes = static_cast<size_t>(nbytes);
        tensors_.push_back(tv);
        cursor = end_off;
    }

    if (cursor != data_bytes) return fail("trailing data in data section");
    return true;
}

}  // namespace suzu::nn
