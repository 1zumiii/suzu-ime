#include "hollow/legacy_words.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace suzu::input::hollow {

namespace fs = std::filesystem;
using suzu::input::UserWords;
using suzu::input::WordKey;

std::optional<UserWords::Entry> from_legacy(const std::string & key, int commits, double dee, uint64_t tick,
                                            const std::string & prefix) {
    const size_t tab = key.find('\t');
    if (tab == std::string::npos || tab == 0 || tab + 1 >= key.size() || key[0] == '\x01') return std::nullopt;
    std::string code = key.substr(0, tab);
    while (!code.empty() && code.back() == ' ') code.pop_back();
    // 拼音词的读音只含小写字母与空格；文字表的编码可以是任何可见字符
    const auto plain = [&](char c) { return prefix.empty() ? (c >= 'a' && c <= 'z') || c == ' ' : c >= 0x20 && c < 0x7f; };
    if (code.empty() || !std::all_of(code.begin(), code.end(), plain)) return std::nullopt;
    return UserWords::Entry{WordKey{prefix + code, key.substr(tab + 1)}, {commits, dee, tick}};
}

std::string legacy_signature(const std::string & user_dir, const std::string & name) {
    std::error_code ec;
    uintmax_t size = 0;
    long long newest = 0;
    int files = 0;
    for (const auto & e : fs::directory_iterator(fs::u8path(user_dir) / fs::u8path(name + ".userdb"), ec)) {
        const std::string f = e.path().filename().u8string();
        if (!e.is_regular_file(ec) || f == "LOCK" || f.compare(0, 3, "LOG") == 0) continue;   // 打开过就会变，与内容无关
        size += e.file_size(ec);
        newest = std::max<long long>(newest, e.last_write_time(ec).time_since_epoch().count());
        files++;
    }
    return files ? std::to_string(files) + ":" + std::to_string(size) + ":" + std::to_string(newest) : std::string();
}

LegacyWords parse_snapshot(const std::string & text, const std::string & prefix) {
    LegacyWords w;
    w.damaged = true;                            // 看到类型行才算数
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "#@/db_type\tuserdb") w.damaged = false;
        if (line.compare(0, 8, "#@/tick\t") == 0) w.tick = std::strtoull(line.c_str() + 8, nullptr, 10);
        if (line.empty() || line[0] == '#') continue;
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1);
        int c = 0;
        double d = 0;
        unsigned long long t = 0;
        std::optional<UserWords::Entry> e;
        if (b != std::string::npos && std::sscanf(line.c_str() + b + 1, "c=%d d=%lf t=%llu", &c, &d, &t) == 3)
            e = from_legacy(line.substr(0, b), c, d, t, prefix);
        if (e) w.entries.push_back(std::move(*e));
        else w.skipped++;
    }
    for (const auto & e : w.entries) w.tick = std::max(w.tick, e.rec.t);
    return w;
}

uint64_t snapshot_tick(const std::string & path) {
    std::ifstream in(fs::u8path(path), std::ios::binary);
    for (std::string line; std::getline(in, line) && !line.empty() && line[0] == '#';)
        if (line.compare(0, 8, "#@/tick\t") == 0) return std::strtoull(line.c_str() + 8, nullptr, 10);
    return 0;
}

std::string write_snapshot(const UserWords & words, const std::string & name, const std::string & user_id,
                           const std::string & prefix) {
    std::string s = "# Rime user dictionary\n#@/db_name\t" + name + "\n#@/db_type\tuserdb\n#@/rime_version\t1.18.0\n#@/tick\t" +
                    std::to_string(words.tick()) + "\n#@/user_id\t" + user_id + "\n";
    words.each([&](const WordKey & k, const UserWords::Record & r) {
        const bool table = !k.code.empty() && k.code[0] == '/';
        if (table != !prefix.empty()) return;
        char v[96];
        std::snprintf(v, sizeof v, "\tc=%d d=%.9g t=%llu\n", r.c, r.d, static_cast<unsigned long long>(r.t));
        s += k.code.substr(prefix.size()) + " \t" + k.text + v;
    });
    return s;
}

}  // namespace suzu::input::hollow
