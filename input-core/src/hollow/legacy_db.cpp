// 读旧引擎的用户词库（LevelDB，键为“读音 制表符 词”，值为“c=次数 d=权重 t=时刻”）。
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <sstream>

#include "hollow/legacy_words.h"
#include "hollow/level_db.h"

namespace suzu::input::hollow {

namespace {

struct Value { int commits = 0; double dee = 0; uint64_t tick = 0; };

std::optional<Value> unpack(const std::string & s) {
    Value v;
    std::istringstream in(s);
    for (std::string part; in >> part;) {
        if (part.size() < 2 || part[1] != '=') continue;
        const char * at = part.c_str() + 2;
        char * end = nullptr;
        if (part[0] == 'c') v.commits = static_cast<int>(std::strtol(at, &end, 10));
        else if (part[0] == 'd') v.dee = std::min(10000.0, std::strtod(at, &end));
        else if (part[0] == 't') v.tick = std::strtoull(at, &end, 10);
        else continue;
        if (end == at) return std::nullopt;
    }
    return v;
}

}  // namespace

std::optional<LegacyWords> read_legacy(const std::string & user_dir, const std::string & name, const std::string & prefix) {
    namespace fs = std::filesystem;
    const auto db = read_level_db((fs::u8path(user_dir) / fs::u8path(name + ".userdb")).u8string());
    if (!db) return std::nullopt;
    LegacyWords w;
    w.damaged = db->damaged;
    w.unreadable = db->unreadable;
    for (const auto & [key, value] : db->rows) {
        if (key == "\x01/tick") w.tick = std::strtoull(value.c_str(), nullptr, 10);
        if (key.empty() || key[0] == '\x01') continue;             // 词库自己的信息
        const auto v = unpack(value);
        auto e = v ? from_legacy(key, v->commits, v->dee, v->tick, prefix) : std::nullopt;
        if (e) w.entries.push_back(std::move(*e));
        else w.skipped++;
    }
    return w;
}

}  // namespace suzu::input::hollow
