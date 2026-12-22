#include "logic/recent_words.h"

#include <algorithm>
#include <cstdio>

#include "logic/clock.h"
#include "logic/files.h"
#include "logic/lua_sort.h"
#include "logic/personal_pairs.h"

namespace suzu::logic {

bool RecentWords::eligible(const std::string & type) {
    return type == "phrase" || type == "user_phrase" || type == "sentence";
}

void RecentWords::init(const std::string & path, const RecentConfig & cfg, PersonalPairs * pp) {
    cfg_ = cfg;
    pp_ = cfg.pairs ? pp : nullptr;
    path_ = path;
    words_.clear();
    const int64_t window_start = now_sec() - cfg_.window_sec;
    std::vector<std::string> lines;
    if (!read_lines(path_, lines)) return;
    struct R { int64_t ts; std::string text; };
    std::vector<R> raw;
    for (const auto & line : lines) {
        // ^(%d+)\t(.+)$
        size_t i = 0;
        while (i < line.size() && line[i] >= '0' && line[i] <= '9') i++;
        if (i == 0 || i >= line.size() || line[i] != '\t' || i + 1 >= line.size()) continue;
        const int64_t ts = std::strtoll(line.substr(0, i).c_str(), nullptr, 10);
        std::string text = line.substr(i + 1);
        if (ts >= window_start) {
            auto it = words_.find(text);
            if (it == words_.end()) it = words_.emplace(text, Word{ts, 0}).first;
            it->second.count++;
            if (ts > it->second.last) it->second.last = ts;
        }
        raw.push_back({ts, std::move(text)});
    }
    const size_t maxr = static_cast<size_t>(std::max(0, cfg_.max_records));
    if (raw.size() <= maxr) return;
    std::vector<std::string> dropped;
    for (size_t i = 0; i < raw.size() - maxr; i++) dropped.push_back(std::to_string(raw[i].ts) + "\t" + raw[i].text);
    if (!archive_append(path_, dropped)) return;   // 归档写不进去就先不截断
    std::string text;
    for (size_t i = raw.size() - maxr; i < raw.size(); i++) text += std::to_string(raw[i].ts) + "\t" + raw[i].text + "\n";
    std::FILE * f = std::fopen(path_.c_str(), "wb");
    if (!f) return;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
}

void RecentWords::update_config(const RecentConfig & cfg) {
    const bool expanded = cfg.window_sec > cfg_.window_sec;
    cfg_ = cfg;
    if (!expanded || path_.empty()) return;
    std::vector<std::string> lines;
    if (!read_lines(path_, lines)) return;
    words_.clear();
    const int64_t window_start = now_sec() - cfg_.window_sec;
    for (const auto & line : lines) {
        size_t i = 0;
        while (i < line.size() && line[i] >= '0' && line[i] <= '9') i++;
        if (i == 0 || i >= line.size() || line[i] != '\t' || i + 1 >= line.size()) continue;
        const int64_t ts = std::strtoll(line.substr(0, i).c_str(), nullptr, 10);
        if (ts < window_start) continue;
        std::string text = line.substr(i + 1);
        auto it = words_.find(text);
        if (it == words_.end()) it = words_.emplace(text, Word{ts, 0}).first;
        it->second.count++;
        if (ts > it->second.last) it->second.last = ts;
    }
}

void RecentWords::on_commit(const CommitRecord & rec, bool pairs_off, bool recent_off, bool no_log) {
    undo_.reset();   // 新的上屏：上一次的记录不再可撤回
    if (no_log) {
        if (pp_) pp_->reset();
        return;
    }
    if (rec.type == "formula") {
        // 造词工坊变体：不写近期学习，并断开个人词对前词，防止把变体前后的普通词误连成词对
        if (pp_) pp_->reset();
        return;
    }
    if (!eligible(rec.type)) return;
    const std::string & text = rec.text;
    if (text.empty() || text.find_first_of("\t\r\n") != std::string::npos) return;
    const int64_t now = now_sec();
    if (pp_) pp_->record(text, now, pairs_off);
    if (recent_off) return;
    const std::string line = std::to_string(now - now % 60) + "\t" + text;
    auto it = words_.find(text);
    undo_ = Undo{text, line, it != words_.end() ? std::optional<Word>(it->second) : std::nullopt, now};
    append_text(path_, line + "\n");
    if (it != words_.end()) { it->second.last = now; it->second.count++; }
    else words_[text] = Word{now, 1};
}

void RecentWords::undo_last(const std::string & word, int64_t max_age, std::optional<int64_t> now_opt) {
    const int64_t now = now_opt ? *now_opt : now_sec();
    if (!undo_ || undo_->text != word || now < undo_->ts || now - undo_->ts > max_age) return;
    if (undo_->before) words_[word] = *undo_->before;
    else words_.erase(word);
    remove_recent_line(path_, undo_->line);
    undo_.reset();
}

void RecentWords::seal() {
    undo_.reset();
    if (pp_) pp_->seal();
}

bool RecentWords::filter(const std::string & code, const std::vector<Cand> & buf, const PersonalSwitches & sw,
                         RankHints & hints, std::vector<int> & order) const {
    // ^[a-z' ]+$
    if (code.empty()) return false;
    for (char c : code) if (!((c >= 'a' && c <= 'z') || c == '\'' || c == ' ')) return false;
    const int64_t now = now_sec();
    hints = RankHints{};
    hints.input = code;
    hints.valid = true;
    for (size_t i = 0; i < buf.size(); i++) {
        const auto & c = buf[i];
        hints.ro.emplace(c.text, static_cast<int>(i) + 1);
        if (eligible(c.type)) {
            auto it = words_.find(c.text);
            if (it != words_.end() && it->second.count >= cfg_.min_count && now - it->second.last <= cfg_.window_sec)
                hints.rec[c.text] = 1;
        }
    }
    order.clear();
    if (cfg_.unified) {
        for (size_t i = 0; i < buf.size(); i++) order.push_back(static_cast<int>(i));
        return true;
    }
    // 找出窗口内用过的、或与上一个词有个人词对的候选；词对命中的优先，其余按最近时间，取前 max_boost 个
    std::optional<std::string> prev;
    if (pp_) prev = pp_->prev(now);
    struct Pick { int pos; int64_t last; int count; double pair; };
    std::vector<Pick> picked;
    // 只提升覆盖整段输入的候选：短词提到整句前面，按空格就只上屏前一两个字
    size_t full_end = 0;
    for (const auto & c : buf) full_end = std::max(full_end, c.end);
    for (size_t i = 0; i < buf.size(); i++) {
        const auto & c = buf[i];
        if (!eligible(c.type) || c.end != full_end) continue;
        auto it = words_.find(c.text);
        const Word * e = it == words_.end() ? nullptr : &it->second;
        double pe = (prev && !sw.pairs_off) ? pp_->eff(*prev, c.text, now) : 0;
        if (prev && !sw.corr_off) {
            const double ce = pp_->choice_eff(*prev, code, c.text, now);
            if (ce * 1.5 > pe) pe = ce * 1.5;
        }
        const bool recent = !sw.recent_off && e && e->count >= cfg_.min_count && now - e->last <= cfg_.window_sec;
        if (recent || pe >= cfg_.min_pair) {
            picked.push_back({static_cast<int>(i) + 1, e ? e->last : 0, e ? e->count : 0,
                              pe >= cfg_.min_pair ? pe : 0});
        }
    }
    auto better = [](const Pick & a, const Pick & b) {
        if (a.pair != b.pair) return a.pair > b.pair;
        if (a.last != b.last) return a.last > b.last;
        return a.count > b.count;
    };
    lua_sort(picked, better);
    if (static_cast<int>(picked.size()) > cfg_.max_boost) picked.resize(std::max(0, cfg_.max_boost));
    // 已经排在目标位置之前的不动；其余的依次插入到 idx、idx+1……
    std::vector<Pick> move;
    std::vector<char> skip(buf.size() + 2, 0);
    for (const auto & p : picked) {
        if (p.pos > cfg_.idx + static_cast<int>(move.size())) {
            move.push_back(p);
            skip[p.pos] = 1;
        } else {
            skip[p.pos] = 0;
        }
    }
    if (move.empty()) {
        for (size_t i = 0; i < buf.size(); i++) order.push_back(static_cast<int>(i));
        return true;
    }
    lua_sort(move, better);
    std::vector<int> rest;
    for (size_t i = 0; i < buf.size(); i++) if (!skip[i + 1]) rest.push_back(static_cast<int>(i));
    const int insert_at = std::min(cfg_.idx, static_cast<int>(rest.size()) + 1);
    for (int i = 0; i < insert_at - 1; i++) order.push_back(rest[i]);
    for (const auto & p : move) order.push_back(p.pos - 1);
    for (int i = std::max(0, insert_at - 1); i < static_cast<int>(rest.size()); i++) order.push_back(rest[i]);
    return true;
}

}  // namespace suzu::logic
