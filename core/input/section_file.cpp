#include "input/section_file.h"

#include "input/flush_file.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <process.h>
#define SUZU_GETPID _getpid
#else
#include <unistd.h>
#define SUZU_GETPID getpid
#endif

namespace suzu::input {

namespace fs = std::filesystem;

namespace {

constexpr char kMagic[8] = {'S', 'U', 'Z', 'U', 'S', 'E', 'C', 'T'};
constexpr uint32_t kByteOrder = 0x01020304;

struct Header {
    char magic[8];
    uint32_t kind, version, byte_order, sections;
    uint64_t size;                          // 整个文件
    uint64_t check;                         // 段表的校验
};
struct Entry { uint32_t count, width; uint64_t at; };   // 各段的位置按 8 字节对齐

std::string hex(uint64_t v) {
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}

}  // namespace

uint64_t hash64(const void * p, size_t n, uint64_t h) {
    const auto * c = static_cast<const unsigned char *>(p);
    for (size_t i = 0; i < n; i++) h = (h ^ c[i]) * 0x100000001b3ull;
    return h;
}

std::unique_ptr<SectionFile> SectionFile::make(const Format & f, const std::vector<Part> & parts) {
    std::vector<Entry> table(parts.size());
    uint64_t at = sizeof(Header) + table.size() * sizeof(Entry);
    for (size_t i = 0; i < parts.size(); i++) {
        table[i] = {static_cast<uint32_t>(parts[i].count), f.widths[i], at};
        at = (at + parts[i].count * f.widths[i] + 7) / 8 * 8;
    }
    Header h{};
    std::memcpy(h.magic, kMagic, sizeof kMagic);
    h.kind = f.kind;
    h.version = f.version;
    h.byte_order = kByteOrder;
    h.sections = static_cast<uint32_t>(parts.size());
    h.size = at;
    h.check = hash64(table.data(), table.size() * sizeof(Entry));
    std::unique_ptr<SectionFile> x(new SectionFile);
    x->owned_.assign(at / 8, 0);
    char * d = reinterpret_cast<char *>(x->owned_.data());
    std::memcpy(d, &h, sizeof h);
    std::memcpy(d + sizeof h, table.data(), table.size() * sizeof(Entry));
    for (size_t i = 0; i < parts.size(); i++)
        if (parts[i].count) std::memcpy(d + table[i].at, parts[i].data, parts[i].count * f.widths[i]);
    return x->attach(d, at, f, nullptr) ? std::move(x) : nullptr;
}

bool SectionFile::attach(const char * d, size_t size, const Format & f, std::string * err) {
    const auto fail = [&](const char * why) { if (err) *err = why; return false; };
    const size_t n = f.widths.size();
    Header h;
    if (size < sizeof h + n * sizeof(Entry)) return fail("索引文件不完整");
    std::memcpy(&h, d, sizeof h);
    if (std::memcmp(h.magic, kMagic, sizeof kMagic) != 0 || h.kind != f.kind || h.version != f.version || h.byte_order != kByteOrder ||
        h.sections != n) return fail("索引文件的格式或版本不符");
    std::vector<Entry> table(n);
    std::memcpy(table.data(), d + sizeof h, n * sizeof(Entry));
    if (h.size != size || h.check != hash64(table.data(), n * sizeof(Entry))) return fail("索引文件不完整");
    for (size_t i = 0; i < n; i++) {
        const Entry & e = table[i];
        if (e.width != f.widths[i] || e.at % 8 || e.at > size || uint64_t{e.count} * e.width > size - e.at) return fail("索引文件不完整");
        count_.push_back(e.count);
        at_.push_back(e.at);
    }
    data_ = d;
    size_ = size;
    return true;
}

std::unique_ptr<SectionFile> SectionFile::open(const std::string & path, const Format & f, std::string * err) {
    std::unique_ptr<SectionFile> x(new SectionFile);
    x->map_ = std::make_unique<MappedFile>();
    if (!x->map_->open(path)) { if (err) *err = "打不开索引文件"; return nullptr; }
    return x->attach(x->map_->data(), x->map_->size(), f, err) ? std::move(x) : nullptr;
}

bool SectionFile::write(const std::string & path) const {
    const fs::path to = fs::u8path(path), tmp = fs::u8path(path + "." + std::to_string(SUZU_GETPID()) + ".tmp");
    std::error_code ec;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(data_, static_cast<std::streamsize>(size_));
        out.close();
        if (!out || !flush_file(tmp)) { fs::remove(tmp, ec); return false; }
    }
    fs::rename(tmp, to, ec);
    if (!ec) return true;
    std::error_code ignored;
    fs::remove(tmp, ignored);
    return false;
}

std::string CacheName::path() const { return (fs::u8path(dir) / name).u8string(); }

namespace {
std::string alias_from, alias_to;
}

void set_source_alias(const std::string & from, const std::string & to) {
    alias_from = from;
    alias_to = to;
}

CacheName cache_name(const std::string & dir, const std::string & what, const SectionFile::Format & f,
                     const std::vector<std::string> & sources, uint64_t salt) {
    uint64_t which = hash64(&salt, sizeof salt), state = hash64(&f.version, sizeof f.version);
    // 手动重建时换一代文件名，旧引擎仍可使用映射中的索引。未重建过的目录沿用原来的名字。
    std::ifstream generation(fs::u8path(dir) / "generation", std::ios::binary);
    uint64_t revision = 0;
    if (generation >> revision) state = hash64(&revision, sizeof revision, state);
    for (const auto & s : sources) {
        std::error_code e1, e2;
        const fs::path p = fs::u8path(s);
        const uint64_t size = fs::file_size(p, e1);
        const auto time = fs::last_write_time(p, e2).time_since_epoch().count();
        const uint64_t stat[2] = {e1 ? ~uint64_t{0} : size, e2 ? 0 : static_cast<uint64_t>(time)};
        const bool aliased = !alias_from.empty() && s.compare(0, alias_from.size(), alias_from) == 0;
        const std::string at = aliased ? alias_to + s.substr(alias_from.size()) : s;
        which = hash64(at.c_str(), at.size() + 1, which);
        state = hash64(stat, sizeof stat, state);
    }
    const std::string prefix = what + "-" + hex(which) + "-";
    return {dir, prefix, prefix + hex(state) + ".bin"};
}

bool make_cache_dir(const CacheName & c) {
    std::error_code ec;
    fs::create_directories(fs::u8path(c.dir), ec);
    return !ec;
}

namespace {
thread_local std::vector<std::string> * used_names = nullptr;

template <class Drop> void drop_files(const std::string & dir, Drop && drop) {
    std::error_code ec;
    for (fs::directory_iterator it(fs::u8path(dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code ignored;
        if (it->path().extension() == ".bin" && drop(it->path().filename().u8string())) fs::remove(it->path(), ignored);
    }
}
}

void drop_stale(const CacheName & c) {
    drop_files(c.dir, [&](const std::string & n) { return n != c.name && n.compare(0, c.prefix.size(), c.prefix) == 0; });
}

CacheUse::CacheUse(std::vector<std::string> * names) : outer_(std::exchange(used_names, names)) {}
CacheUse::~CacheUse() { used_names = outer_; }
void CacheUse::note(const CacheName & c) { if (used_names) used_names->push_back(c.name); }

void drop_unused(const std::string & dir, const std::vector<std::string> & used) {
    drop_files(dir, [&](const std::string & n) { return std::find(used.begin(), used.end(), n) == used.end(); });
}

}  // namespace suzu::input
