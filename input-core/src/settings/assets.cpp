#include "settings/assets.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <tuple>

#include "settings/models/model_manager.h"

namespace fs = std::filesystem;

namespace suzu::input::assets {

namespace {

struct Stamp {
    uint64_t size = 0;
    long long mtime = 0;
    bool operator==(const Stamp & o) const { return size == o.size && mtime == o.mtime; }
};

bool stamp_of(const fs::path & p, Stamp * out) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    const auto sz = fs::file_size(p, ec);
    if (ec) return false;
    const auto t = fs::last_write_time(p, ec);
    if (ec) return false;
    out->size = (uint64_t)sz;
    out->mtime = (long long)t.time_since_epoch().count();
    return true;
}

// 缓存文件每行：sha256 \t 大小 \t 修改时间 \t 路径
using Cache = std::map<std::string, std::pair<Stamp, std::string>>;

Cache read_cache(const std::string & file) {
    Cache c;
    if (file.empty()) return c;
    std::ifstream in(fs::u8path(file), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string sha, size, mtime, path;
        if (!std::getline(ls, sha, '\t') || !std::getline(ls, size, '\t') || !std::getline(ls, mtime, '\t') ||
            !std::getline(ls, path))
            continue;
        if (sha.size() != 64 || path.empty()) continue;
        Stamp s;
        s.size = std::strtoull(size.c_str(), nullptr, 10);
        s.mtime = std::strtoll(mtime.c_str(), nullptr, 10);
        c[path] = {s, sha};
    }
    return c;
}

void write_cache(const std::string & file, const Cache & c) {
    if (file.empty()) return;
    std::error_code ec;
    fs::create_directories(fs::u8path(file).parent_path(), ec);
    fs::path tmp = fs::u8path(file);
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        for (const auto & kv : c)
            out << kv.second.second << '\t' << kv.second.first.size << '\t' << kv.second.first.mtime << '\t' << kv.first << '\n';
        if (!out) { fs::remove(tmp, ec); return; }
    }
    fs::rename(tmp, fs::u8path(file), ec);
    if (ec) fs::remove(tmp, ec);
}

std::string lower(std::string s) {
    for (auto & ch : s) if (ch >= 'A' && ch <= 'F') ch = (char)(ch - 'A' + 'a');
    return s;
}

}  // namespace

std::string locate(const Want & want, const std::string & own_dir, const std::vector<std::string> & other_dirs,
                   const std::string & cache_file) {
    std::error_code ec;
    const std::string sha = lower(want.sha256);
    const bool known = sha.size() == 64 && want.size != 0;
    Cache cache;
    bool loaded = false, dirty = false;
    // 文件内容与 want 的 SHA-256 一致（哈希按 路径+大小+修改时间 缓存，同一个文件只算一次）
    const auto matches = [&](const fs::path & p, const Stamp & st) {
        if (!loaded) { cache = read_cache(cache_file); loaded = true; }
        const std::string key = p.generic_u8string();
        auto hit = cache.find(key);
        if (hit != cache.end() && hit->second.first == st) return hit->second.second == sha;
        std::string hex;
        uint64_t n = 0;
        if (!models::sha256_file(p.u8string(), &hex, &n)) return false;
        cache[key] = {st, hex};
        dirty = true;
        return hex == sha;
    };

    std::string found;
    if (!want.name.empty() && !own_dir.empty()) {
        const fs::path own = fs::u8path(own_dir) / fs::u8path(want.name);
        Stamp st;
        // 自己目录里的文件：大小已知时要一致；verify_own 时还要校验值一致。不合格的不算，继续在其他目录里找
        if (stamp_of(own, &st) && (want.size == 0 || st.size == want.size) &&
            (!want.verify_own || !known || matches(own, st)))
            found = own.generic_u8string();
    }
    if (found.empty() && known) {
        for (const auto & d : other_dirs) {
            if (d.empty()) continue;
            fs::directory_iterator it(fs::u8path(d), ec), end;
            if (ec) { ec.clear(); continue; }
            for (; it != end && found.empty(); it.increment(ec)) {
                if (ec) break;
                Stamp st;
                if (!stamp_of(it->path(), &st) || st.size != want.size) continue;
                if (matches(it->path(), st)) found = it->path().generic_u8string();
            }
            if (!found.empty()) break;
        }
    }
    if (dirty) {
        // 只留仍然存在的文件，免得缓存越积越多
        for (auto it = cache.begin(); it != cache.end();) {
            if (fs::is_regular_file(fs::u8path(it->first), ec)) ++it;
            else it = cache.erase(it);
        }
        write_cache(cache_file, cache);
    }
    return found;
}

bool inside(const std::string & path, const std::string & dir) {
    if (path.empty() || dir.empty()) return false;
    std::error_code ec;
    const fs::path p = fs::weakly_canonical(fs::u8path(path), ec);
    if (ec) return false;
    const fs::path d = fs::weakly_canonical(fs::u8path(dir), ec);
    if (ec) return false;
    auto pi = p.begin();
    for (auto di = d.begin(); di != d.end(); ++di, ++pi) {
        if (pi == p.end()) return false;
        if (*di == fs::path()) continue;
        if (*pi != *di) return false;
    }
    return pi != p.end();
}

}  // namespace suzu::input::assets
