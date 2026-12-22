#include "sync/snapshot_patch.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

#include "sync/crypto.h"

namespace suzu::input::sync {

namespace {

constexpr std::string_view kMagic = "suzu-snapshot-patch 1", kName = "#@/db_name\t";

template <class F> bool each_line(std::string_view s, F && f) {
    while (!s.empty()) {
        const size_t e = s.find('\n');
        if (e == std::string_view::npos || !f(s.substr(0, e))) return false;   // 最后一行也要有换行
        s.remove_prefix(e + 1);
    }
    return true;
}

// 一个词：键为“读音 \t词”，value 为次数与热度，t 为时刻
struct Row { std::string_view value; uint64_t t; };
struct ByWord {   // 与用户词的存放顺序一致：先比读音，再比词
    bool operator()(std::string_view a, std::string_view b) const {
        const auto split = [](std::string_view k) {
            const size_t tab = k.find('\t');
            std::string_view code = k.substr(0, tab);
            while (!code.empty() && code.back() == ' ') code.remove_suffix(1);
            return std::pair(code, k.substr(tab + 1));
        };
        return split(a) < split(b);
    }
};
struct Snapshot {
    std::string head;
    std::map<std::string_view, Row, ByWord> rows;
};

bool number(std::string_view s, uint64_t * out) {
    if (s.empty() || s.size() > 19) return false;
    *out = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        *out = *out * 10 + static_cast<uint64_t>(c - '0');
    }
    return true;
}

bool parse_row(std::string_view line, std::string_view * key, Row * r) {
    const size_t a = line.find('\t'), b = a == std::string_view::npos ? a : line.find('\t', a + 1), t = line.rfind(" t=");
    if (b == std::string_view::npos || t == std::string_view::npos || t < b) return false;
    *key = line.substr(0, b);
    r->value = line.substr(b + 1, t - b - 1);
    return number(line.substr(t + 3), &r->t);
}

bool parse(std::string_view text, Snapshot * s) {
    return each_line(text, [&](std::string_view line) {
        if (line.empty() || line[0] == '#') { s->head.append(line).append("\n"); return true; }
        std::string_view key;
        Row r;
        return parse_row(line, &key, &r) && s->rows.emplace(key, r).second;
    });
}

std::string render(const Snapshot & s) {
    std::string out = s.head;
    for (const auto & [key, r] : s.rows) out.append(key).append("\t").append(r.value).append(" t=").append(std::to_string(r.t)).append("\n");
    return out;
}

}  // namespace

std::string snapshot_id(const std::string & snapshot) {
    std::string s;
    s.reserve(snapshot.size() + 1);
    for (size_t at = 0; at < snapshot.size();) {
        const size_t e = std::min(snapshot.find('\n', at), snapshot.size());
        std::string_view line(snapshot.data() + at, e - at);
        at = e + 1;
        if (line.substr(0, kName.size()) == kName) continue;
        for (char c : line) if (c != '\r') s += c;
        s += '\n';
    }
    return to_hex(blake2b(s, 32));
}

std::string make_patch(const std::string & base, const std::string & now) {
    Snapshot a, b;
    if (!parse(base, &a) || !parse(now, &b)) return {};
    // 大多数词只是时刻一起后移：取最常见的移动量
    std::map<int64_t, size_t> moves;
    for (const auto & [key, r] : b.rows) {
        const auto it = a.rows.find(key);
        if (it != a.rows.end() && it->second.value == r.value) moves[static_cast<int64_t>(r.t - it->second.t)]++;
    }
    int64_t shift = 0;
    size_t most = 0;
    for (const auto & [move, n] : moves) if (n > most) { most = n; shift = move; }

    std::string out = std::string(kMagic) + "\n" + snapshot_id(base) + "\n" + snapshot_id(now) + "\n" + std::to_string(shift) + "\n" + b.head;
    for (const auto & [key, r] : b.rows) {
        const auto it = a.rows.find(key);
        if (it != a.rows.end() && it->second.value == r.value && it->second.t + static_cast<uint64_t>(shift) == r.t) continue;
        out.append("+").append(key).append("\t").append(r.value).append(" t=").append(std::to_string(r.t)).append("\n");
    }
    for (const auto & [key, r] : a.rows) if (!b.rows.count(key)) out.append("-").append(key).append("\n");
    std::string check;
    return apply_patch(base, out, &check) && check == now ? out : std::string();
}

bool apply_patch(const std::string & base, const std::string & patch, std::string * out) {
    Snapshot s;
    if (!parse(base, &s)) return false;
    s.head.clear();
    int n = 0;
    std::string want;
    const bool ok = each_line(patch, [&](std::string_view line) {
        switch (n++) {
            case 0: return line == kMagic;
            case 1: return line == snapshot_id(base);
            case 2: want = line; return true;
            case 3: {
                const bool back = !line.empty() && line[0] == '-';
                uint64_t shift = 0;
                if (!number(line.substr(back ? 1 : 0), &shift)) return false;
                for (auto & [key, r] : s.rows) r.t = back ? r.t - shift : r.t + shift;
                return true;
            }
            default: break;
        }
        if (line.empty()) { s.head += "\n"; return true; }
        const std::string_view body = line.substr(1);
        std::string_view key;
        Row r;
        if (line[0] == '#') s.head.append(line).append("\n");
        else if (line[0] == '-') return s.rows.erase(body) == 1;
        else if (line[0] == '+' && parse_row(body, &key, &r)) s.rows.insert_or_assign(key, r);
        else return false;
        return true;
    });
    if (!ok || n < 4) return false;
    *out = render(s);
    return snapshot_id(*out) == want;
}

}  // namespace suzu::input::sync
