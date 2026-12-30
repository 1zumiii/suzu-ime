#include "sync/mapping_sync.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <tuple>
#include <vector>

#include "sync/crypto.h"

namespace suzu::input::sync {
namespace {

namespace fs = std::filesystem;
std::mutex mapping_mutex;

// 每个（键，候选）独立计数。首次出现为 1，删除为 2，主动加回为 3，依此类推。
// 排序单独计数，避免调整位置让已删除的候选复活。相同版本以位置、候选文本稳定打破平局。
using Key = std::pair<std::string, std::string>;
struct Entry {
    int64_t version = 0;
    int64_t order_version = 0;
    int position = 0;
    bool live() const { return version % 2 != 0; }
};
using State = std::map<Key, Entry>;
using Rows = std::map<std::string, std::vector<std::string>>;

Rows visible(const State & state) {
    Rows rows;
    for (const auto & [k, e] : state)
        if (e.live()) rows[k.first].push_back(k.second);
    for (auto & [key, values] : rows) {
        const auto & name = key;
        std::sort(values.begin(), values.end(), [&](const auto & a, const auto & b) {
            return std::tie(state.at({name, a}).position, a) < std::tie(state.at({name, b}).position, b);
        });
    }
    return rows;
}

std::string encode(const State & state) {
    std::ostringstream out;
    out << "mapping-v1\n";
    for (const auto & [k, e] : state)
        out << e.version << '\t' << e.order_version << '\t' << e.position << '\t' << k.first << '\t' << k.second << '\n';
    return out.str();
}

bool decode(const std::string & data, State & state) {
    std::istringstream in(data);
    std::string line;
    if (!std::getline(in, line) || line != "mapping-v1" || data.back() != '\n') return false;
    while (std::getline(in, line)) {
        std::istringstream row(line);
        Entry e;
        Key k;
        if (!(row >> e.version >> e.order_version >> e.position) || row.get() != '\t' ||
            !std::getline(row, k.first, '\t') || !std::getline(row, k.second) ||
            e.version <= 0 || e.order_version <= 0 || e.position < 0 ||
            e.version >= INT64_MAX - 1 || e.order_version >= INT64_MAX - 1 ||
            k.first.empty() || k.first.front() == '#' || k.first.front() == ' ' || k.first.back() == ' ' ||
            k.first.find_first_of("\r\v\f") != std::string::npos || k.second.empty() ||
            k.second.find_first_of(" \t\r\v\f") != std::string::npos || line.find('\0') != std::string::npos ||
            !state.emplace(k, e).second) return false;
    }
    return true;
}

bool read(const fs::path & path, std::string & text) {
    std::error_code ec;
    if (!fs::exists(path, ec)) return !ec;
    if (!fs::is_regular_file(path, ec)) return false;
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    char buf[8192];
    while (file.read(buf, sizeof(buf))) text.append(buf, sizeof(buf));
    text.append(buf, static_cast<size_t>(file.gcount()));
    return file.eof() && !file.bad();
}

bool replace(const fs::path & path, const std::string & text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    auto tmp = path;
    tmp += ".sync-new";
    std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
    file << text;
    file.close();
    if (!file) return false;
    fs::rename(tmp, path, ec);
    return !ec;
}

// 保留本地注释、空行和键的顺序，不把注释发送给对端。
struct Document {
    Rows rows;
    std::vector<std::pair<bool, std::string>> lines;

    bool parse(const std::string & text) {
        std::istringstream in(text);
        std::string line;
        std::set<Key> seen;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#' || line.find('\t') == std::string::npos) {
                lines.emplace_back(false, line);
                continue;
            }
            auto tab = line.find('\t');
            auto key = line.substr(0, tab);
            key.erase(0, key.find_first_not_of(" \v\f"));
            key.erase(key.find_last_not_of(" \v\f") + 1);
            if (key.empty() || key.front() == '#' || line.find('\0') != std::string::npos ||
                line.find('\r') != std::string::npos) return false;
            if (!rows.count(key)) lines.emplace_back(true, key);
            std::istringstream values(line.substr(tab + 1));
            std::string value;
            while (values >> value)
                if (seen.emplace(key, value).second) rows[key].push_back(value);
        }
        return true;
    }

    std::string render(Rows remaining) const {
        std::string text;
        auto append = [&](const std::string & key, const std::vector<std::string> & values) {
            text += key;
            for (size_t i = 0; i < values.size(); ++i) text += (i ? " " : "\t") + values[i];
            text += "\n";
        };
        for (const auto & [is_key, line] : lines) {
            if (!is_key) text += line + "\n";
            else if (auto it = remaining.find(line); it != remaining.end()) {
                append(line, it->second);
                remaining.erase(it);
            }
        }
        for (const auto & [key, values] : remaining) append(key, values);
        return text;
    }
};

bool sync_file(const std::string & dir, const State & incoming, std::string * before_text, std::string * out, std::string * err) {
    std::lock_guard<std::mutex> guard(mapping_mutex);
    const auto root = fs::u8path(dir);
    const auto live = root / "emoji_custom.txt";
    const auto meta = root / "suzu_sync" / "mapping_state.tsv";
    const auto pending = root / "suzu_sync" / "mapping_pending.tsv";
    std::string text, saved, journal;
    Document doc;
    State state;
    *err = "无法读取候选映射或同步记录";
    if (dir.empty() || !read(live, text) || !read(meta, saved) || !read(pending, journal) || !doc.parse(text)) return false;
    // 跨文件提交中断时，仅在新映射已落盘的情况下接纳对应版本，避免把半次写入误当作用户编辑。
    if (!journal.empty()) {
        if (journal.substr(0, 65) == to_hex(blake2b(text, 32)) + "\n") {
            saved = journal.substr(65);
            if (!replace(meta, saved)) return false;
        }
        std::error_code ec;
        fs::remove(pending, ec);
        if (ec) return false;
    }
    if (!saved.empty() && !decode(saved, state)) return false;
    auto before = visible(state);
    std::set<Key> present;
    for (const auto & [key, values] : doc.rows) {
        const bool changed = before[key] != values;
        for (size_t i = 0; i < values.size(); ++i) {
            const Key k{key, values[i]};
            present.insert(k);
            auto & e = state[k];
            if (!e.live()) ++e.version;
            if (changed && (!e.order_version || e.position != static_cast<int>(i))) {
                ++e.order_version;
                e.position = static_cast<int>(i);
            }
        }
    }
    for (auto & [k, e] : state)
        if (e.live() && !present.count(k)) ++e.version;
    if (before_text) *before_text = encode(state);
    for (const auto & [k, remote] : incoming) {
        auto & e = state[k];
        // 并发调整同一候选时优先靠前的位置。
        if (std::make_tuple(remote.version, remote.order_version, -remote.position) >
            std::make_tuple(e.version, e.order_version, -e.position)) e = remote;
    }
    const auto next = encode(state);
    *err = "无法保存候选映射或同步记录";
    if (next != saved) {
        auto rows = visible(state);
        if (rows != doc.rows) {
            const auto updated = doc.render(std::move(rows));
            std::string check;
            if (!replace(pending, to_hex(blake2b(updated, 32)) + "\n" + next) ||
                !read(live, check) || check != text || !replace(live, updated)) return false;
            if (!replace(meta, next)) return false;
            std::error_code ec;
            fs::remove(pending, ec);
            if (ec) return false;
        } else if (!replace(meta, next)) return false;
    }
    if (out) *out = next;
    err->clear();
    return true;
}

}  // namespace

bool export_mapping(const std::string & dir, std::string * out, std::string * err) {
    return sync_file(dir, {}, nullptr, out, err);
}

bool exchange_mapping(const std::string & dir, const std::string * remote, std::string * before, std::string * after, std::string * err) {
    State incoming;
    if (remote && !decode(*remote, incoming)) {
        *err = "对方的候选映射格式错误";
        return false;
    }
    return sync_file(dir, incoming, before, after, err);
}

bool merge_mapping(const std::string & dir, const std::string & data, std::string * err) {
    return exchange_mapping(dir, &data, nullptr, nullptr, err);
}

}  // namespace suzu::input::sync
