#include "sync/habits_sync.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>
#include <vector>

namespace suzu::input::sync {

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxRecentRecords = 3000;

std::mutex & habits_mutex() {
    static std::mutex m;
    return m;
}

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

bool read_file_text(const fs::path & p, std::string * out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    *out = ss.str();
    return true;
}

bool write_file_atomic(const fs::path & p, const std::string & data) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    const fs::path tmp = p.parent_path() / (p.filename().u8string() + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!out.good()) return false;
    }
    fs::rename(tmp, p, ec);
    if (ec) {
        fs::remove(p, ec);
        ec.clear();
        fs::rename(tmp, p, ec);
    }
    return !ec;
}

std::vector<std::string> split_tab(const std::string & line) {
    std::vector<std::string> out;
    size_t s = 0;
    while (true) {
        const size_t e = line.find('\t', s);
        out.push_back(line.substr(s, e == std::string::npos ? std::string::npos : e - s));
        if (e == std::string::npos) break;
        s = e + 1;
    }
    return out;
}

// ---------- 小黑屋状态表 ----------

struct ColdKey {
    std::string kind;   // drop / hide / reduce / pin
    std::string word;
    std::string code;   // drop 时为空

    bool operator<(const ColdKey & o) const {
        return std::tie(kind, word, code) < std::tie(o.kind, o.word, o.code);
    }
};

struct ColdEntry {
    bool alive = false;
    int64_t ts = 0;
};

using ColdMap = std::map<ColdKey, ColdEntry>;

bool valid_kind(const std::string & k) {
    return k == "drop" || k == "hide" || k == "reduce" || k == "pin";
}

// 读 suzu/cold_word_drop.tsv 里的当前活跃规则集合
std::set<ColdKey> read_live_cold(const fs::path & tsv) {
    std::set<ColdKey> out;
    std::string text;
    if (!read_file_text(tsv, &text)) return out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const auto c = split_tab(line);
        if (c.size() < 2 || !valid_kind(c[0]) || c[1].empty()) continue;
        if (c[0] == "drop") {
            out.insert(ColdKey{"drop", c[1], ""});
        } else if (c.size() >= 3 && !c[2].empty()) {
            out.insert(ColdKey{c[0], c[1], c[2]});
        }
    }
    return out;
}

ColdMap parse_cold_state(const std::string & text) {
    ColdMap m;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto c = split_tab(line);
        if (c.size() < 4) continue;
        const bool alive = c[0] == "1";
        const int64_t ts = std::strtoll(c[1].c_str(), nullptr, 10);
        const std::string & kind = c[2];
        const std::string & word = c[3];
        const std::string code = c.size() >= 5 ? c[4] : "";
        if (!valid_kind(kind) || word.empty()) continue;
        if (kind != "drop" && code.empty()) continue;
        ColdKey k{kind, word, kind == "drop" ? "" : code};
        auto it = m.find(k);
        if (it == m.end() || ts > it->second.ts || (ts == it->second.ts && alive && !it->second.alive)) {
            m[k] = ColdEntry{alive, ts};
        }
    }
    return m;
}

std::string serialize_cold_state(const ColdMap & m) {
    std::string out = "# alive\tts\tkind\tword\tcode\n";
    for (const auto & kv : m) {
        out += (kv.second.alive ? "1\t" : "0\t");
        out += std::to_string(kv.second.ts) + "\t" + kv.first.kind + "\t" + kv.first.word;
        if (!kv.first.code.empty()) out += "\t" + kv.first.code;
        out.push_back('\n');
    }
    return out;
}

std::string serialize_live_cold(const ColdMap & m) {
    // 保持与 cold_word_drop.cpp 相同的区块顺序：drop -> hide -> reduce -> pin
    static const char * kOrder[] = {"drop", "hide", "reduce", "pin"};
    std::string out;
    for (const char * kind : kOrder) {
        for (const auto & kv : m) {
            if (!kv.second.alive || kv.first.kind != kind) continue;
            out += kv.first.kind + "\t" + kv.first.word;
            if (kv.first.kind != "drop") out += "\t" + kv.first.code;
            out.push_back('\n');
        }
    }
    return out;
}

// 根据当前 suzu/cold_word_drop.tsv 刷新状态表（新增置 alive=1，被删置墓碑 alive=0）
ColdMap refresh_local_cold_state(const fs::path & user_dir, int64_t ts_now) {
    const fs::path live_path = user_dir / "suzu" / "cold_word_drop.tsv";
    const fs::path state_path = user_dir / "suzu_sync" / "cold_state.tsv";
    std::string state_text;
    ColdMap state = read_file_text(state_path, &state_text) ? parse_cold_state(state_text) : ColdMap{};
    const auto live = read_live_cold(live_path);

    for (const auto & k : live) {
        auto it = state.find(k);
        if (it == state.end() || !it->second.alive) {
            state[k] = ColdEntry{true, ts_now};
        }
    }
    for (auto & kv : state) {
        if (kv.second.alive && live.find(kv.first) == live.end()) {
            kv.second = ColdEntry{false, ts_now};
        }
    }
    return state;
}

// ---------- 最近用词 ----------

struct RecentRow {
    int64_t ts = 0;
    std::string word;
    bool operator<(const RecentRow & o) const {
        return std::tie(ts, word) < std::tie(o.ts, o.word);
    }
    bool operator==(const RecentRow & o) const {
        return ts == o.ts && word == o.word;
    }
};

std::vector<RecentRow> parse_recent(const std::string & text) {
    std::vector<RecentRow> rows;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t i = 0;
        while (i < line.size() && line[i] >= '0' && line[i] <= '9') i++;
        if (i == 0 || i >= line.size() || line[i] != '\t' || i + 1 >= line.size()) continue;
        const int64_t ts = std::strtoll(line.substr(0, i).c_str(), nullptr, 10);
        std::string word = line.substr(i + 1);
        if (word.find('\t') != std::string::npos) continue;
        rows.push_back(RecentRow{ts, std::move(word)});
    }
    return rows;
}

std::string serialize_recent(std::vector<RecentRow> & rows) {
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    if (rows.size() > kMaxRecentRecords) {
        rows.erase(rows.begin(), rows.end() - static_cast<std::ptrdiff_t>(kMaxRecentRecords));
    }
    std::string out;
    out.reserve(rows.size() * 24);
    for (const auto & r : rows) {
        out += std::to_string(r.ts) + "\t" + r.word + "\n";
    }
    return out;
}

}  // namespace

bool export_cold_state(const std::string & user_dir, std::string * out, std::string * err, int64_t now_ms_override) {
    std::lock_guard<std::mutex> lk(habits_mutex());
    const fs::path dir = fs::u8path(user_dir);
    const int64_t ts = now_ms_override > 0 ? now_ms_override : now_ms();
    const ColdMap state = refresh_local_cold_state(dir, ts);
    const std::string serialized = serialize_cold_state(state);
    if (!state.empty()) {
        if (!write_file_atomic(dir / "suzu_sync" / "cold_state.tsv", serialized)) {
            if (err) *err = "写不进小黑屋同步状态";
            return false;
        }
    }
    *out = state.empty() ? std::string() : serialized;
    return true;
}

bool merge_cold_state(const std::string & user_dir, const std::string & remote, bool * changed, std::string * err,
                      int64_t now_ms_override) {
    if (changed) *changed = false;
    std::lock_guard<std::mutex> lk(habits_mutex());
    const fs::path dir = fs::u8path(user_dir);
    const int64_t ts = now_ms_override > 0 ? now_ms_override : now_ms();
    ColdMap merged = refresh_local_cold_state(dir, ts);
    const std::string before_live = serialize_live_cold(merged);

    const ColdMap incoming = parse_cold_state(remote);
    for (const auto & kv : incoming) {
        auto it = merged.find(kv.first);
        if (it == merged.end() || kv.second.ts > it->second.ts ||
            (kv.second.ts == it->second.ts && kv.second.alive && !it->second.alive)) {
            merged[kv.first] = kv.second;
        }
    }
    const std::string after_live = serialize_live_cold(merged);
    if (!merged.empty()) {
        if (!write_file_atomic(dir / "suzu_sync" / "cold_state.tsv", serialize_cold_state(merged))) {
            if (err) *err = "写不进小黑屋同步状态";
            return false;
        }
    }
    if (after_live != before_live) {
        if (!write_file_atomic(dir / "suzu" / "cold_word_drop.tsv", after_live)) {
            if (err) *err = "写不进小黑屋词表";
            return false;
        }
        if (changed) *changed = true;
    }
    return true;
}

bool export_recent_words(const std::string & user_dir, std::string * out, std::string * err) {
    (void)err;
    std::lock_guard<std::mutex> lk(habits_mutex());
    std::string text;
    if (!read_file_text(fs::u8path(user_dir) / "recent_words.tsv", &text)) {
        out->clear();
        return true;
    }
    auto rows = parse_recent(text);
    *out = serialize_recent(rows);
    return true;
}

bool merge_recent_words(const std::string & user_dir, const std::string & remote, bool * changed, std::string * err) {
    if (changed) *changed = false;
    std::lock_guard<std::mutex> lk(habits_mutex());
    const fs::path path = fs::u8path(user_dir) / "recent_words.tsv";
    std::string local_text;
    const bool had_local = read_file_text(path, &local_text);
    auto rows = had_local ? parse_recent(local_text) : std::vector<RecentRow>{};
    const std::string before = serialize_recent(rows);

    auto incoming = parse_recent(remote);
    rows.insert(rows.end(), std::make_move_iterator(incoming.begin()), std::make_move_iterator(incoming.end()));
    const std::string after = serialize_recent(rows);
    if (after == before && had_local) return true;
    if (after.empty() && !had_local) return true;
    if (!write_file_atomic(path, after)) {
        if (err) *err = "写不进最近用词";
        return false;
    }
    if (changed) *changed = true;
    return true;
}

}  // namespace suzu::input::sync
