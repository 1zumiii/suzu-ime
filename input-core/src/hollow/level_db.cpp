#include "hollow/level_db.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string_view>
#include <vector>

namespace suzu::input::hollow {

namespace fs = std::filesystem;

namespace {

// ------------------------------------------------------------------ 基本编码

struct Reader {                                 // 越界后 ok 为 false，之后读到的都是空
    std::string_view s;
    bool ok = true;

    std::string_view bytes(uint64_t n) {
        if (n > s.size()) { ok = false; s = {}; return {}; }
        const auto r = s.substr(0, static_cast<size_t>(n));
        s.remove_prefix(static_cast<size_t>(n));
        return r;
    }
    uint64_t fixed(int n) {
        const auto b = bytes(static_cast<uint64_t>(n));
        uint64_t v = 0;
        for (size_t i = 0; i < b.size(); i++) v |= static_cast<uint64_t>(static_cast<unsigned char>(b[i])) << (8 * i);
        return v;
    }
    uint64_t varint() {
        uint64_t v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            const uint64_t b = fixed(1);
            if (!ok) return 0;
            v |= (b & 0x7f) << shift;
            if (!(b & 0x80)) return v;
        }
        ok = false;
        return 0;
    }
    std::string_view text() { return bytes(varint()); }
};

uint32_t masked_crc(std::string_view a, std::string_view b) {   // CRC-32C，按 LevelDB 的办法打乱
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0x82f63b78u : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = ~0u;
    for (const auto part : {a, b}) for (unsigned char x : part) c = table[(c ^ x) & 0xff] ^ (c >> 8);
    c = ~c;
    return ((c >> 15) | (c << 17)) + 0xa282ead8u;
}

std::string read_file(const fs::path & p, bool * ok, bool * unreadable) {
    std::ifstream in(p, std::ios::binary);
    std::string s{std::istreambuf_iterator<char>(in), {}};
    *ok = in.is_open() && !in.bad();
    std::error_code ec;
    if (!*ok && fs::exists(p, ec)) *unreadable = true;
    return s;
}

// ------------------------------------------------------------------ 同一个键留最新的一条

struct Rows {
    struct Row { uint64_t seq = 0; bool live = false; std::string value; };
    std::map<std::string, Row> all;
    void put(std::string key, uint64_t seq, bool live, std::string_view value) {
        const auto [it, fresh] = all.try_emplace(std::move(key));
        if (fresh || seq >= it->second.seq) it->second = {seq, live, live ? std::string(value) : std::string()};
    }
};

// ------------------------------------------------------------------ 日志：MANIFEST 与 *.log 用同一种

// 逐条交出记录。末尾没写完的一条是正常退出也会有的，不算损坏
template <class F> bool each_record(const std::string & file, F && f) {
    constexpr size_t kBlock = 32768, kHeader = 7;
    std::string rec;
    bool open = false;
    for (size_t at = 0; at + kHeader <= file.size();) {
        const size_t left = kBlock - at % kBlock;
        if (left < kHeader) { at += left; continue; }
        Reader r{std::string_view(file).substr(at, left)};
        const auto crc = static_cast<uint32_t>(r.fixed(4));
        const uint64_t n = r.fixed(2), type = r.fixed(1);
        if (type == 0 && n == 0) { at += left; continue; }      // 预留的空白
        if (kHeader + n > left) return false;
        if (at + kHeader + n > file.size()) return true;
        const auto data = r.bytes(n);
        if (type < 1 || type > 4 || masked_crc(std::string_view(file).substr(at + 6, 1), data) != crc) return false;
        at += kHeader + static_cast<size_t>(n);
        if (type == 1 || type == 2) rec.clear();                // 1 整条，2 开头，3 中间，4 结尾
        else if (!open) continue;
        rec += data;
        open = type == 2 || type == 3;
        if (!open && !f(std::string_view(rec))) return false;
    }
    return true;
}

bool read_log(const std::string & file, Rows & out) {
    return each_record(file, [&](std::string_view rec) {
        Reader r{rec};
        uint64_t seq = r.fixed(8);
        for (uint64_t n = r.fixed(4); n && r.ok; n--, seq++) {
            const uint64_t type = r.fixed(1);
            const auto key = r.text(), value = type == 1 ? r.text() : std::string_view{};
            if (!r.ok || type > 1) return false;
            out.put(std::string(key), seq, type == 1, value);
        }
        return r.ok;
    });
}

struct Version {
    std::set<uint64_t> tables;
    uint64_t log = 0, prev_log = 0;
};

bool read_manifest(const std::string & file, Version & v) {
    bool any = false;
    const bool ok = each_record(file, [&](std::string_view rec) {
        Reader r{rec};
        while (r.ok && !r.s.empty()) {
            switch (r.varint()) {
                case 1: r.text(); break;                                              // 比较器
                case 2: v.log = r.varint(); break;
                case 3: case 4: r.varint(); break;                                    // 下一个文件号，最后的序号
                case 5: r.varint(); r.text(); break;                                  // 压实进度
                case 6: r.varint(); v.tables.erase(r.varint()); break;
                case 7: r.varint(); v.tables.insert(r.varint()); r.varint(); r.text(); r.text(); break;
                case 9: v.prev_log = r.varint(); break;
                default: return false;
            }
        }
        any = true;
        return r.ok;
    });
    return ok && any;
}

// ------------------------------------------------------------------ 表

std::optional<std::string> read_block(const std::string & file, uint64_t offset, uint64_t size) {
    if (offset > file.size() || size > file.size() || file.size() - offset < size + 5) return std::nullopt;
    const std::string_view all(file);
    const auto body = all.substr(static_cast<size_t>(offset), static_cast<size_t>(size));
    Reader tail{all.substr(static_cast<size_t>(offset + size), 5)};
    const auto type = tail.bytes(1);
    if (static_cast<uint32_t>(tail.fixed(4)) != masked_crc(body, type)) return std::nullopt;
    if (type[0] == 0) return std::string(body);
    if (type[0] == 1) return unsnap(std::string(body));
    return std::nullopt;
}

template <class F> bool each_entry(const std::string & block, F && f) {
    if (block.size() < 4) return false;
    const uint64_t restarts = Reader{std::string_view(block).substr(block.size() - 4)}.fixed(4);
    if (restarts > (block.size() - 4) / 4) return false;
    Reader r{std::string_view(block).substr(0, block.size() - 4 - static_cast<size_t>(restarts) * 4)};
    std::string key;
    while (!r.s.empty()) {
        const uint64_t shared = r.varint(), fresh = r.varint(), n = r.varint();
        const auto tail = r.bytes(fresh), value = r.bytes(n);
        if (!r.ok || shared > key.size()) return false;
        key.resize(static_cast<size_t>(shared));
        key += tail;
        if (!f(std::string_view(key), value)) return false;
    }
    return true;
}

bool read_table(const std::string & file, Rows & out) {
    if (file.size() < 48) return false;
    Reader foot{std::string_view(file).substr(file.size() - 48)};
    if (Reader{foot.s.substr(40)}.fixed(8) != 0xdb4775248b80fb57ull) return false;
    foot.varint(), foot.varint();                                 // 元信息块用不到
    const uint64_t at = foot.varint(), size = foot.varint();
    const auto index = foot.ok ? read_block(file, at, size) : std::nullopt;
    if (!index) return false;
    bool whole = true;                                            // 坏掉一块不影响读其余的
    const bool ok = each_entry(*index, [&](std::string_view, std::string_view handle) {
        Reader h{handle};
        const uint64_t offset = h.varint(), n = h.varint();
        const auto block = h.ok ? read_block(file, offset, n) : std::nullopt;
        whole = block && each_entry(*block, [&](std::string_view key, std::string_view value) {
            if (key.size() < 8) return false;
            const uint64_t tag = Reader{key.substr(key.size() - 8)}.fixed(8);
            if ((tag & 0xff) > 1) return false;
            out.put(std::string(key.substr(0, key.size() - 8)), tag >> 8, (tag & 0xff) == 1, value);
            return true;
        }) && whole;
        return true;
    });
    return ok && whole;
}

}  // namespace

std::optional<std::string> unsnap(const std::string & in) {
    Reader r{in};
    const uint64_t want = r.varint();
    if (!r.ok || want > (uint64_t{1} << 30)) return std::nullopt;
    std::string out;
    while (!r.s.empty()) {
        const auto tag = static_cast<unsigned>(r.fixed(1));
        uint64_t n = tag >> 2, back = 0;
        switch (tag & 3) {
            case 0:
                if (n >= 60) n = r.fixed(static_cast<int>(n) - 59);
                out += r.bytes(n + 1);
                if (!r.ok || out.size() > want) return std::nullopt;
                continue;
            case 1: back = (static_cast<uint64_t>(tag >> 5) << 8) | r.fixed(1); n = 4 + (n & 7); break;
            case 2: back = r.fixed(2); n++; break;
            default: back = r.fixed(4); n++; break;
        }
        if (!r.ok || !back || back > out.size() || out.size() + n > want) return std::nullopt;
        for (uint64_t i = 0; i < n; i++) out += out[out.size() - static_cast<size_t>(back)];
    }
    if (out.size() != want) return std::nullopt;
    return out;
}

std::optional<LevelDbRows> read_level_db(const std::string & dir) {
    const fs::path root = fs::u8path(dir);
    std::error_code ec;
    std::map<uint64_t, fs::path> tables, logs;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().u8string();
        const size_t dot = name.find('.');
        if (dot == 0 || dot == std::string::npos || name.find_first_not_of("0123456789") != dot) continue;
        const std::string ext = name.substr(dot);
        const uint64_t n = std::strtoull(name.c_str(), nullptr, 10);
        if (ext == ".ldb" || ext == ".sst") tables[n] = it->path();
        if (ext == ".log") logs[n] = it->path();
    }

    LevelDbRows out;
    Version v;
    bool ok = false;
    std::string current = read_file(root / "CURRENT", &ok, &out.unreadable);
    while (!current.empty() && (current.back() == '\n' || current.back() == '\r')) current.pop_back();
    if (ok && current.compare(0, 9, "MANIFEST-") == 0 && current.find_first_of("/\\") == std::string::npos) {
        const std::string manifest = read_file(root / fs::u8path(current), &ok, &out.unreadable);
        ok = ok && read_manifest(manifest, v);
    } else {
        ok = false;
    }
    if (!ok) {                                   // 清单读不了：全部文件都看，同一个键以序号最大的为准
        if (tables.empty() && logs.empty()) return std::nullopt;
        out.damaged = true;
        v = {};
        for (const auto & t : tables) v.tables.insert(t.first);
    }

    Rows rows;
    size_t opened = 0;
    for (const uint64_t n : v.tables) {
        const auto it = tables.find(n);
        const std::string file = it == tables.end() ? std::string() : read_file(it->second, &ok, &out.unreadable);
        if (it != tables.end() && ok) opened++;
        if (it == tables.end() || !ok || !read_table(file, rows)) out.damaged = true;
    }
    for (const auto & [n, path] : logs) {
        if (n < v.log && n != v.prev_log) continue;               // 内容已经进了表
        const std::string file = read_file(path, &ok, &out.unreadable);
        if (ok) opened++;
        if (!ok || !read_log(file, rows)) out.damaged = true;
    }
    if (out.damaged && (!opened || rows.all.empty())) return std::nullopt;
    for (auto & [key, row] : rows.all) if (row.live) out.rows.emplace(key, std::move(row.value));
    return out;
}

}  // namespace suzu::input::hollow
