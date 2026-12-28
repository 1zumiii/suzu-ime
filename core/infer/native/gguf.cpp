#include "infer/native/gguf.h"

#include <cstring>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#else
#include <sys/mman.h>
#include <sys/stat.h>
#endif

namespace suzu::nn {

namespace {

enum Type : uint32_t { U8, I8, U16, I16, U32, I32, F32, Bool, Str, Arr, U64, I64, F64 };

size_t type_size(uint32_t t) {
    switch (t) {
        case U8: case I8: case Bool: return 1;
        case U16: case I16: return 2;
        case U32: case I32: case F32: return 4;
        case U64: case I64: case F64: return 8;
        default: return 0;
    }
}

// 顺序读取；越界后 ok 为 false，之后读出的都是零
struct Reader {
    const unsigned char * p;
    size_t left;
    bool ok = true;

    const unsigned char * take(uint64_t n) {
        if (!ok || n > left) { ok = false; return nullptr; }
        const auto * at = p;
        p += n;
        left -= (size_t)n;
        return at;
    }
    template<class T> T get() {
        T v{};
        if (const auto * at = take(sizeof v)) std::memcpy(&v, at, sizeof v);
        return v;
    }
    std::string str() {
        const uint64_t n = get<uint64_t>();
        const auto * at = take(n);
        return at ? std::string(reinterpret_cast<const char *>(at), (size_t)n) : std::string();
    }
};

}  // namespace

std::unique_ptr<Gguf> Gguf::open(FILE * file, std::string * err) {
    std::unique_ptr<Gguf> g(new Gguf());
#if defined(_WIN32)
    HANDLE h = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file)));
    LARGE_INTEGER size{};
    if (h != INVALID_HANDLE_VALUE && GetFileSizeEx(h, &size) && size.QuadPart > 0) {
        if (HANDLE m = CreateFileMappingW(h, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
            g->data_ = static_cast<const unsigned char *>(MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0));
            CloseHandle(m);   // 视图仍持有映射
        }
        g->size_ = (size_t)size.QuadPart;
    }
#else
    struct stat st;
    if (!fstat(fileno(file), &st) && S_ISREG(st.st_mode) && st.st_size > 0) {
        void * p = mmap(nullptr, (size_t)st.st_size, PROT_READ, MAP_SHARED, fileno(file), 0);
        if (p != MAP_FAILED) g->data_ = static_cast<const unsigned char *>(p);
        g->size_ = (size_t)st.st_size;
    }
#endif
    if (!g->data_) {
        if (err) *err = "cannot map file";
        return nullptr;
    }
    if (!g->parse(err)) return nullptr;
    return g;
}

Gguf::~Gguf() {
    if (!data_) return;
#if defined(_WIN32)
    UnmapViewOfFile(data_);
#else
    munmap(const_cast<unsigned char *>(data_), size_);
#endif
}

bool Gguf::parse(std::string * err) {
    auto fail = [&](const std::string & why) {
        if (err) *err = "bad gguf: " + why;
        return false;
    };
    Reader r{data_, size_};
    const auto * magic = r.take(4);
    if (!magic || std::memcmp(magic, "GGUF", 4) != 0) return fail("magic");
    const uint32_t version = r.get<uint32_t>();
    if (version != 2 && version != 3) return fail("version " + std::to_string(version));
    const uint64_t n_tensors = r.get<uint64_t>(), n_kv = r.get<uint64_t>();
    if (n_tensors > 4096 || n_kv > 4096) return fail("counts");
    for (uint64_t i = 0; i < n_kv && r.ok; i++) {
        const std::string key = r.str();
        const uint32_t t = r.get<uint32_t>();
        switch (t) {
            case Str: strs_[key] = r.str(); break;
            case Arr: {   // 词表等数组用不到，跳过
                const uint32_t et = r.get<uint32_t>();
                const uint64_t n = r.get<uint64_t>();
                if (et == Str) {
                    for (uint64_t k = 0; k < n && r.ok; k++) r.take(r.get<uint64_t>());
                } else {
                    const size_t es = type_size(et);
                    if (!es || n > size_ / es) return fail("array " + key);
                    r.take(n * es);
                }
                break;
            }
            case U8: case Bool: ints_[key] = r.get<uint8_t>(); break;
            case I8: ints_[key] = r.get<int8_t>(); break;
            case U16: ints_[key] = r.get<uint16_t>(); break;
            case I16: ints_[key] = r.get<int16_t>(); break;
            case U32: ints_[key] = r.get<uint32_t>(); break;
            case I32: ints_[key] = r.get<int32_t>(); break;
            case U64: case I64: ints_[key] = r.get<int64_t>(); break;
            case F32: reals_[key] = r.get<float>(); break;
            case F64: reals_[key] = r.get<double>(); break;
            default: return fail("type of " + key);
        }
    }
    struct Entry { std::string name; Tensor t; uint64_t offset; };
    std::vector<Entry> entries;
    for (uint64_t i = 0; i < n_tensors && r.ok; i++) {
        Entry e;
        e.name = r.str();
        const uint32_t dims = r.get<uint32_t>();
        if (dims < 1 || dims > 4) return fail("dims of " + e.name);
        uint64_t ne[4] = {1, 1, 1, 1};
        for (uint32_t d = 0; d < dims; d++) ne[d] = r.get<uint64_t>();
        if (!ne[0] || !ne[1] || ne[0] > (1u << 24) || ne[1] > (1u << 24) || ne[2] != 1 || ne[3] != 1)
            return fail("shape of " + e.name);
        e.t.type = (int)r.get<uint32_t>();
        e.t.cols = (int64_t)ne[0];
        e.t.rows = (int64_t)ne[1];
        e.offset = r.get<uint64_t>();
        entries.push_back(std::move(e));
    }
    if (!r.ok) return fail("truncated header");
    const uint64_t align = (uint64_t)integer("general.alignment", 32);
    if (!align || align > 65536 || (align & (align - 1))) return fail("alignment");
    const uint64_t base = ((uint64_t)(r.p - data_) + align - 1) / align * align;
    for (auto & e : entries) {
        uint64_t row;
        if (e.t.type == kF32) row = (uint64_t)e.t.cols * 4;
        else if (e.t.type == kQ8 && e.t.cols % 32 == 0) row = (uint64_t)e.t.cols / 32 * 34;
        else return fail("tensor type of " + e.name);
        const uint64_t bytes = row * (uint64_t)e.t.rows;   // 两个因子都不超过 2^26，不会溢出
        if (e.offset % align || base > size_ || e.offset > size_ - base || bytes > size_ - base - e.offset)
            return fail("tensor " + e.name + " out of file");
        e.t.data = data_ + base + e.offset;
        e.t.bytes = (size_t)bytes;
        tensors_[e.name] = e.t;
    }
    return true;
}

std::string Gguf::str(const std::string & key) const {
    auto it = strs_.find(key);
    return it == strs_.end() ? std::string() : it->second;
}
int64_t Gguf::integer(const std::string & key, int64_t fallback) const {
    auto it = ints_.find(key);
    return it == ints_.end() ? fallback : it->second;
}
double Gguf::real(const std::string & key, double fallback) const {
    auto it = reals_.find(key);
    return it == reals_.end() ? fallback : it->second;
}
const Gguf::Tensor * Gguf::tensor(const std::string & name) const {
    auto it = tensors_.find(name);
    return it == tensors_.end() ? nullptr : &it->second;
}

}  // namespace suzu::nn
