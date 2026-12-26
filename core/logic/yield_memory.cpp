#include "logic/yield_memory.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iterator>

#include "logic/files.h"
#include "logic/utf8.h"

namespace suzu::logic {

namespace {
// 系数由选词记录离线拟合，改动前须重新验收
constexpr double kModel = 0.333, kNoModel = -0.685, kRatio = 0.634, kReject = 0.787, kRepeated = -0.742, kBias = -1.271;
constexpr double kSure = 1.0986;                 // ln 3：把握超过 75% 才让位
constexpr int64_t kWindow = 180 * 86400;
constexpr size_t kMaxEvents = 5000;              // 未整理的行多于此数时整理
constexpr size_t kMaxRows = 20000;

bool number(const std::string & s) {
    return !s.empty() && s.size() < 19 && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}
std::vector<std::string> split(const std::string & s) {
    std::vector<std::string> out;
    size_t b = 0;
    for (size_t p; (p = s.find('\t', b)) != std::string::npos; b = p + 1) out.push_back(s.substr(b, p - b));
    out.push_back(s.substr(b));
    return out;
}
bool plain(const std::string & s) {
    const int n = utf8_len(s);
    return n > 0 && n <= 16 && s.find_first_of("\t\r\n") == std::string::npos;
}
}  // namespace

bool should_yield(const YieldRival & r, std::optional<double> model_diff) {
    double v = kBias + kRatio * std::log((r.count + 0.5) / (r.top_count + 0.5)) + kReject * std::min(r.rejects, 4);
    if (r.rejects >= 2) v += kRepeated;
    v += model_diff ? kModel * std::max(-12.0, std::min(12.0, *model_diff)) : kNoModel;
    return v > kSure;
}

void YieldMemory::apply(const std::string & input, const std::string & top, const std::string & word, int64_t ts) {
    Row & row = rows_[input];
    auto c = std::find_if(row.counts.begin(), row.counts.end(), [&](const Count & x) { return x.word == word; });
    if (c == row.counts.end()) row.counts.push_back({word, 1, ts});
    else { c->n++; c->t = std::max(c->t, ts); }
    auto & rj = row.rejects;
    if (word == top) {
        rj.erase(std::remove_if(rj.begin(), rj.end(), [&](const Reject & x) { return x.top == top; }), rj.end());
        return;
    }
    auto r = std::find_if(rj.begin(), rj.end(), [&](const Reject & x) { return x.top == top && x.word == word; });
    if (r == rj.end()) rj.push_back({top, word, 1, ts});
    else { r->n++; r->t = std::max(r->t, ts); }
}

void YieldMemory::init(const std::string & path) {
    clear();
    path_ = path;
    std::vector<std::string> lines;
    if (path_.empty() || !read_lines(path_, lines)) return;
    size_t events = 0;
    int64_t last = 0;
    for (const auto & line : lines) {
        const auto f = split(line);
        if (f.size() < 4 || f.size() > 6 || !number(f[0]) || !is_lower_alpha(f[1]) || !plain(f[2]) || !plain(f[3])) continue;
        const int64_t ts = std::strtoll(f[0].c_str(), nullptr, 10);
        if (f.size() == 4) {
            apply(f[1], f[2], f[3], ts);
            events++;
        } else if (f.size() == 5 && f[4] == "=" && number(f[3])) {
            rows_[f[1]].counts.push_back({f[2], std::strtod(f[3].c_str(), nullptr), ts});
        } else if (f.size() == 6 && f[5] == "!" && number(f[4])) {
            rows_[f[1]].rejects.push_back({f[2], f[3], std::atoi(f[4].c_str()), ts});
        } else {
            continue;
        }
        last = std::max(last, ts);
    }
    if (events > kMaxEvents) compact(last);
}

void YieldMemory::compact(int64_t now) {
    std::vector<int64_t> times;
    for (const auto & [k, r] : rows_) {
        for (const auto & c : r.counts) times.push_back(c.t);
        for (const auto & x : r.rejects) times.push_back(x.t);
    }
    int64_t from = now - kWindow;
    if (times.size() > kMaxRows) {               // 只留最近用过的
        std::nth_element(times.begin(), times.begin() + static_cast<std::ptrdiff_t>(kMaxRows), times.end(), std::greater<>());
        from = std::max(from, times[kMaxRows] + 1);
    }
    std::string text;
    for (auto it = rows_.begin(); it != rows_.end();) {
        Row & r = it->second;
        r.counts.erase(std::remove_if(r.counts.begin(), r.counts.end(), [&](const Count & c) { return c.t < from; }), r.counts.end());
        r.rejects.erase(std::remove_if(r.rejects.begin(), r.rejects.end(), [&](const Reject & x) { return x.t < from; }), r.rejects.end());
        for (const auto & c : r.counts)
            text += std::to_string(c.t) + "\t" + it->first + "\t" + c.word + "\t" + std::to_string(static_cast<long long>(c.n)) + "\t=\n";
        for (const auto & x : r.rejects)
            text += std::to_string(x.t) + "\t" + it->first + "\t" + x.top + "\t" + x.word + "\t" + std::to_string(x.n) + "\t!\n";
        it = r.counts.empty() && r.rejects.empty() ? rows_.erase(it) : std::next(it);
    }
    const std::string tmp = path_ + ".tmp";
    std::FILE * out = std::fopen(tmp.c_str(), "wb");
    if (!out) return;
    const bool ok = std::fwrite(text.data(), 1, text.size(), out) == text.size();
    if (std::fclose(out) == 0 && ok) replace_file(tmp, path_);
    else std::remove(tmp.c_str());
}

void YieldMemory::clear() {
    path_.clear();
    rows_.clear();
}

std::optional<YieldMemory::Undo> YieldMemory::record(const std::string & input, const std::string & top, const std::string & word, int64_t ts) {
    if (path_.empty() || !is_lower_alpha(input) || input.size() > 48 || !plain(top) || !plain(word) || han_count(word) < 1) return std::nullopt;
    const int64_t minute = ts - ts % 60;
    Undo u{input, top, word, std::to_string(minute) + "\t" + input + "\t" + top + "\t" + word, rows_[input], {}};
    apply(input, top, word, minute);
    u.after = rows_[input];
    append_text(path_, u.line + "\n");
    return u;
}

std::optional<YieldRival> YieldMemory::rival(const std::string & input, const std::string & top) const {
    const auto it = rows_.find(input);
    if (it == rows_.end()) return std::nullopt;
    YieldRival r;
    for (const auto & c : it->second.counts) {
        if (c.word == top) r.top_count = c.n;
        else if (c.n > r.count || (c.n == r.count && c.word > r.word)) { r.word = c.word; r.count = c.n; }
    }
    if (r.word.empty()) return std::nullopt;
    for (const auto & x : it->second.rejects) if (x.top == top && x.word == r.word) r.rejects = x.n;
    return r;
}

void YieldMemory::revert(const Undo & u) {
    const auto it = rows_.find(u.input);
    if (it == rows_.end()) return;
    Row & row = it->second;
    if (row.counts == u.after.counts && row.rejects == u.after.rejects) {
        row = u.before;
    } else {                                     // 别的会话又记过这串拼音：只退掉这一次
        const auto less = [](auto & list, auto && same) {
            const auto x = std::find_if(list.begin(), list.end(), same);
            if (x != list.end() && --x->n <= 0) list.erase(x);
        };
        less(row.counts, [&](const Count & c) { return c.word == u.word; });
        if (u.word != u.top) less(row.rejects, [&](const Reject & x) { return x.top == u.top && x.word == u.word; });
        else for (const auto & was : u.before.rejects) {   // 被它清零的连续改选接着算
            if (was.top != u.top) continue;
            const auto x = std::find_if(row.rejects.begin(), row.rejects.end(), [&](const Reject & r) { return r.top == was.top && r.word == was.word; });
            if (x == row.rejects.end()) row.rejects.push_back(was);
            else x->n += was.n;
        }
    }
    if (row.counts.empty() && row.rejects.empty()) rows_.erase(it);
    remove_recent_line(path_, u.line);
}

}  // namespace suzu::logic
