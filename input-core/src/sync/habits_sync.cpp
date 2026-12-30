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

// 读 suzu/cold_word_drop.tsv 里的当前活跃规则，保持文件里的顺序（置顶词的先后有意义：最新置顶的在前）
std::vector<ColdKey> read_live_cold(const fs::path & tsv) {
    std::vector<ColdKey> out;
    std::set<ColdKey> seen;
    std::string text;
    if (!read_file_text(tsv, &text)) return out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const auto c = split_tab(line);
        if (c.size() < 2 || !valid_kind(c[0]) || c[1].empty()) continue;
        ColdKey k;
        if (c[0] == "drop") k = ColdKey{"drop", c[1], ""};
        else if (c.size() >= 3 && !c[2].empty()) k = ColdKey{c[0], c[1], c[2]};
        else continue;
        if (seen.insert(k).second) out.push_back(std::move(k));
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

// 写回 suzu/cold_word_drop.tsv 的内容，与 cold_word_drop.cpp 的 save_store_tsv 排法一致：
// drop -> hide -> reduce -> pin；前三类是集合，按 (词, 编码) 排序；pin 按编码排序，同一编码下保留先后：
// 这次新出现的置顶词（对方新置顶的）按时间从新到旧排在最前，其余按本机文件里原来的顺序
std::string serialize_live_cold(const ColdMap & m, const std::vector<ColdKey> & local_order) {
    std::string out;
    for (const char * kind : {"drop", "hide", "reduce"}) {
        for (const auto & kv : m) {
            if (!kv.second.alive || kv.first.kind != kind) continue;
            out += kv.first.kind + "\t" + kv.first.word;
            if (kv.first.kind != "drop") out += "\t" + kv.first.code;
            out.push_back('\n');
        }
    }
    std::map<std::string, std::vector<ColdKey>> pins_by_code;   // 编码 -> 本机原有顺序
    std::set<ColdKey> local_pins;
    for (const auto & k : local_order) {
        if (k.kind != "pin") continue;
        auto it = m.find(k);
        if (it == m.end() || !it->second.alive) continue;
        pins_by_code[k.code].push_back(k);
        local_pins.insert(k);
    }
    std::map<std::string, std::vector<std::pair<int64_t, ColdKey>>> fresh_by_code;
    for (const auto & kv : m) {
        if (kv.first.kind != "pin" || !kv.second.alive || local_pins.count(kv.first)) continue;
        fresh_by_code[kv.first.code].push_back({kv.second.ts, kv.first});
    }
    std::set<std::string> codes;
    for (const auto & kv : pins_by_code) codes.insert(kv.first);
    for (const auto & kv : fresh_by_code) codes.insert(kv.first);
    for (const auto & code : codes) {
        auto & fresh = fresh_by_code[code];
        std::sort(fresh.begin(), fresh.end(), [](const auto & a, const auto & b) {
            if (a.first != b.first) return a.first > b.first;
            return a.second < b.second;
        });
        std::vector<ColdKey> order;
        for (auto & f : fresh) order.push_back(f.second);
        for (auto & k : pins_by_code[code]) order.push_back(k);
        for (const auto & k : order) out += "pin\t" + k.word + "\t" + k.code + "\n";
    }
    return out;
}

// 规则是什么时候改的：最晚不过文件的修改时间。不用导出的时刻，否则早先的改动晚一点同步，会盖掉别的设备后来的改动
int64_t changed_at(const fs::path & file, int64_t now) {
    std::error_code ec;
    const auto t = fs::last_write_time(file, ec);
    if (ec) return now;
    using namespace std::chrono;
    const auto age = duration_cast<milliseconds>(fs::file_time_type::clock::now() - t).count();
    return std::min<int64_t>(now, now_ms() - age);
}

// 根据当前 suzu/cold_word_drop.tsv 刷新状态表（新增置 alive=1，被删置墓碑 alive=0）。*live 为文件里的规则（按原顺序）
ColdMap refresh_local_cold_state(const fs::path & user_dir, int64_t ts_now, std::vector<ColdKey> * live_out = nullptr) {
    const fs::path live_path = user_dir / "suzu" / "cold_word_drop.tsv";
    const fs::path state_path = user_dir / "suzu_sync" / "cold_state.tsv";
    std::string state_text;
    ColdMap state = read_file_text(state_path, &state_text) ? parse_cold_state(state_text) : ColdMap{};
    const auto live_order = read_live_cold(live_path);
    const std::set<ColdKey> live(live_order.begin(), live_order.end());
    const int64_t at = changed_at(live_path, ts_now);

    for (const auto & k : live) {
        auto it = state.find(k);
        if (it == state.end() || !it->second.alive) {
            state[k] = ColdEntry{true, it == state.end() ? at : std::max(at, it->second.ts + 1)};
        }
    }
    for (auto & kv : state) {
        if (kv.second.alive && live.find(kv.first) == live.end()) {
            kv.second = ColdEntry{false, std::max(at, kv.second.ts + 1)};   // 总比它自己上一次的状态新
        }
    }
    if (live_out) *live_out = live_order;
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

std::string serialize_rows(const std::vector<RecentRow> & rows) {
    std::string out;
    out.reserve(rows.size() * 24);
    for (const auto & r : rows) out += std::to_string(r.ts) + "\t" + r.word + "\n";
    return out;
}

// 导出：按时间升序取最新 kMaxRecentRecords 行（同一分钟用了几次同一个词就有几行，不去重）
std::string serialize_recent(std::vector<RecentRow> & rows) {
    std::stable_sort(rows.begin(), rows.end());
    if (rows.size() > kMaxRecentRecords) {
        rows.erase(rows.begin(), rows.end() - static_cast<std::ptrdiff_t>(kMaxRecentRecords));
    }
    return serialize_rows(rows);
}

// 合并：时间戳取整到分钟，同一 (时间, 词) 可以有几行，表示那一分钟用了几次。
// 两端的同一行取较多的一边（对方发回的本机记录不会重复计数，真实的多次使用也不会被并成一次）。
// 按时间截断而不按来源：从新往旧数，排在合并结果最新 kMaxRecentRecords 行之外的对方行才丢；
// 本机原有的行一律保留，超出部分留给 RecentWords::init 按原逻辑归档截断
std::vector<RecentRow> merge_rows(const std::vector<RecentRow> & local, const std::vector<RecentRow> & remote) {
    std::map<RecentRow, std::pair<int, int>> count;   // 行 -> (本机次数, 对方次数)
    for (const auto & r : local) count[r].first++;
    for (const auto & r : remote) count[r].second++;
    size_t total = 0;
    for (auto it = count.rbegin(); it != count.rend(); ++it) {   // map 按时间升序：倒着走就是从新到旧
        auto & c = it->second;
        if (total >= kMaxRecentRecords) c.second = std::min(c.second, c.first);
        total += static_cast<size_t>(std::max(c.first, c.second));
    }
    std::vector<RecentRow> out;
    out.reserve(total);
    for (const auto & kv : count) {
        const int n = std::max(kv.second.first, kv.second.second);
        for (int i = 0; i < n; i++) out.push_back(kv.first);
    }
    return out;
}

}  // namespace

bool exchange_cold_state(const std::string & user_dir, const std::string * remote, std::string * before, std::string * after,
                         bool * changed, std::string * err, int64_t now_ms_override) {
    if (changed) *changed = false;
    std::lock_guard<std::mutex> lk(habits_mutex());
    const fs::path dir = fs::u8path(user_dir);
    const int64_t ts = now_ms_override > 0 ? now_ms_override : now_ms();
    std::vector<ColdKey> local_order;
    ColdMap merged = refresh_local_cold_state(dir, ts, &local_order);
    if (before) *before = merged.empty() ? std::string() : serialize_cold_state(merged);
    if (remote) {
        const std::string before_live = serialize_live_cold(merged, local_order);
        const ColdMap incoming = parse_cold_state(*remote);
        for (const auto & kv : incoming) {
            auto it = merged.find(kv.first);
            if (it == merged.end() || kv.second.ts > it->second.ts ||
                (kv.second.ts == it->second.ts && kv.second.alive && !it->second.alive)) {
                merged[kv.first] = kv.second;
            }
        }
        const std::string after_live = serialize_live_cold(merged, local_order);
        // 先写词表，再写状态表。反过来时，中断在两者之间，状态表里有、词表里还没有的规则下次会被当成本机删掉的
        if (after_live != before_live) {
            if (!write_file_atomic(dir / "suzu" / "cold_word_drop.tsv", after_live)) {
                if (err) *err = "写不进小黑屋词表";
                return false;
            }
            if (changed) *changed = true;
        }
    }
    const std::string state = merged.empty() ? std::string() : serialize_cold_state(merged);
    if (!state.empty() && !write_file_atomic(dir / "suzu_sync" / "cold_state.tsv", state)) {
        if (err) *err = "写不进小黑屋同步状态";
        return false;
    }
    if (after) *after = state;
    return true;
}

bool export_cold_state(const std::string & user_dir, std::string * out, std::string * err, int64_t now_ms_override) {
    return exchange_cold_state(user_dir, nullptr, nullptr, out, nullptr, err, now_ms_override);
}

bool merge_cold_state(const std::string & user_dir, const std::string & remote, bool * changed, std::string * err,
                      int64_t now_ms_override) {
    return exchange_cold_state(user_dir, &remote, nullptr, nullptr, changed, err, now_ms_override);
}

bool exchange_recent_words(const std::string & user_dir, const std::string * remote, std::string * before, std::string * after,
                           bool * changed, std::string * err) {
    if (changed) *changed = false;
    std::lock_guard<std::mutex> lk(habits_mutex());
    const fs::path path = fs::u8path(user_dir) / "recent_words.tsv";
    std::string text;
    auto rows = read_file_text(path, &text) ? parse_recent(text) : std::vector<RecentRow>{};
    std::stable_sort(rows.begin(), rows.end());
    if (before) {
        auto copy = rows;
        *before = serialize_recent(copy);
    }
    if (remote) {
        auto merged = merge_rows(rows, parse_recent(*remote));
        if (merged != rows) {   // 对方没有本机缺的记录时不动文件（打字时追加的行也不会被覆盖）
            if (!write_file_atomic(path, serialize_rows(merged))) {
                if (err) *err = "写不进最近用词";
                return false;
            }
            if (changed) *changed = true;
            rows = std::move(merged);
        }
    }
    if (after) *after = serialize_recent(rows);
    return true;
}

bool export_recent_words(const std::string & user_dir, std::string * out, std::string * err) {
    return exchange_recent_words(user_dir, nullptr, nullptr, out, nullptr, err);
}

bool merge_recent_words(const std::string & user_dir, const std::string & remote, bool * changed, std::string * err) {
    return exchange_recent_words(user_dir, &remote, nullptr, nullptr, changed, err);
}

}  // namespace suzu::input::sync
