#include "logic/personal_pairs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "logic/clock.h"
#include "logic/files.h"
#include "logic/utf8.h"

namespace suzu::logic {

namespace {
constexpr double kTau = 14 * 86400.0;
constexpr int64_t kWindow = 90 * 86400;
constexpr size_t kMaxRecords = 6000;
constexpr int64_t kGap = 20;
constexpr int kMaxChars = 8;
constexpr double kChoiceTau = 30 * 86400.0;
constexpr int64_t kChoiceWindow = 180 * 86400;
constexpr size_t kChoiceMax = 4000;

bool all_digits(const std::string & s) {
    if (s.empty()) return false;
    for (char c : s) if (c < '0' || c > '9') return false;
    return true;
}
bool is_hex(const std::string & s) {
    if (s.empty()) return false;
    for (char c : s) if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    return true;
}
std::vector<std::string> split_tab(const std::string & s) {
    std::vector<std::string> out;
    size_t st = 0;
    for (;;) {
        size_t p = s.find('\t', st);
        out.push_back(s.substr(st, p == std::string::npos ? std::string::npos : p - st));
        if (p == std::string::npos) break;
        st = p + 1;
    }
    return out;
}
// Lua 的 tonumber 对十进制数字串：位数多时转成浮点，这里只用于时间戳，按 int64 解析即可
int64_t to_i64(const std::string & s) { return std::strtoll(s.c_str(), nullptr, 10); }

// [%d%.]+ 且 tonumber 成功
bool parse_weight(const std::string & s, double & w) {
    if (s.empty()) return false;
    for (char c : s) if (!(c == '.' || (c >= '0' && c <= '9'))) return false;
    char * end = nullptr;
    w = std::strtod(s.c_str(), &end);
    return end && *end == 0 && s != ".";
}

std::string fmt_g(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%g", v);
    return buf;
}
}  // namespace

bool pairs_usable(const std::string & text) {
    if (text.empty() || text.find_first_of("\t\r\n") != std::string::npos) return false;
    if (!has_non_ascii(text)) return false;
    const int n = utf8_len(text);
    return (n < 0 ? 99 : n) <= kMaxChars;
}

uint64_t PersonalPairs::fnv(const std::string & s) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned char c : s) h = (h ^ c) * 0x100000001b3ull;
    return h;
}

void PersonalPairs::bump(std::unordered_map<std::string, Row> & tbl, const std::string & key, const std::string & word,
                         double w, int64_t ts, double tau) {
    auto & row = tbl[key];
    auto it = row.find(word);
    if (it == row.end()) {
        row[word] = Entry{w, ts};
    } else {
        Entry & e = it->second;
        e.s = w + e.s * std::exp(std::min(0.0, static_cast<double>(e.t - ts) / tau));
        if (ts > e.t) e.t = ts;
    }
}

bool PersonalPairs::inited() const {
    std::lock_guard<std::mutex> lk(mu_);
    return inited_;
}

int PersonalPairs::load_base(const std::string & file) {
    base_.clear();
    base_salt_.reset();
    std::vector<std::string> lines;
    if (!read_lines(file, lines)) return 0;
    int n = 0;
    for (const auto & line : lines) {
        if (line.rfind("#salt\t", 0) == 0) {
            size_t i = 6;
            size_t j = i;
            while (j < line.size() && std::isxdigit(static_cast<unsigned char>(line[j]))) j++;
            if (j > i) { base_salt_ = line.substr(i, j - i); continue; }
        }
        auto f = split_tab(line);
        if (f.size() == 2 && is_hex(f[0]) && f[0].size() <= 16 && all_digits(f[1])) {
            base_[std::strtoull(f[0].c_str(), nullptr, 16)] = std::strtod(f[1].c_str(), nullptr);
            n++;
        }
    }
    if (!base_salt_) { base_.clear(); return 0; }
    return n;
}

int PersonalPairs::load_base_for_test(const std::string & file) {
    std::lock_guard<std::mutex> lk(mu_);
    return load_base(file);
}

double PersonalPairs::base_count(const std::string & prev, const std::string & word) const {
    if (!base_salt_) return 0;
    auto it = base_.find(fnv(*base_salt_ + prev + "\1" + word));
    return it == base_.end() ? 0 : it->second;
}

void PersonalPairs::load_choices() {
    if (choice_path_.empty()) return;
    std::vector<std::string> lines;
    if (!read_lines(choice_path_, lines)) return;
    const int64_t now = now_sec();
    struct R { int64_t ts; std::string a, inp, word; double w; };
    std::vector<R> keep;
    std::vector<std::string> old;
    for (const auto & line : lines) {
        auto f = split_tab(line);
        double w;
        if (f.size() == 5 && all_digits(f[0]) && !f[1].empty() && is_lower_alpha(f[2]) && !f[3].empty() &&
            parse_weight(f[4], w)) {
            const int64_t ts = to_i64(f[0]);
            if (now - ts <= kChoiceWindow) keep.push_back({ts, f[1], f[2], f[3], w});
            else old.push_back(line);
        }
    }
    const size_t first = keep.size() > kChoiceMax ? keep.size() - kChoiceMax : 0;
    for (size_t i = first; i < keep.size(); i++)
        bump(choices_, keep[i].a + "\1" + keep[i].inp, keep[i].word, keep[i].w, keep[i].ts, kChoiceTau);
    if (!old.empty() || keep.size() > kChoiceMax) {
        auto line_of = [](const R & r) {
            return std::to_string(r.ts) + "\t" + r.a + "\t" + r.inp + "\t" + r.word + "\t" + fmt_g(r.w);
        };
        for (size_t i = 0; i < first; i++) old.push_back(line_of(keep[i]));
        if (archive_append(choice_path_, old)) {
            const std::string tmp = choice_path_ + ".tmp";
            std::string text;
            for (size_t i = first; i < keep.size(); i++) text += line_of(keep[i]) + "\n";
            std::FILE * out = std::fopen(tmp.c_str(), "wb");
            if (out) {
                std::fwrite(text.data(), 1, text.size(), out);
                std::fclose(out);
                replace_file(tmp, choice_path_);
            }
        }
    }
}

void PersonalPairs::init(const std::string & file_path) {
    std::lock_guard<std::mutex> lk(mu_);
    if (inited_) return;
    inited_ = true;
    path_ = file_path;
    auto with_name = [&](const char * name) {
        const std::string suffix = "recent_pairs.tsv";
        if (path_.size() >= suffix.size() && path_.compare(path_.size() - suffix.size(), suffix.size(), suffix) == 0)
            return path_.substr(0, path_.size() - suffix.size()) + name;
        return path_;
    };
    choice_path_ = with_name("recent_choices.tsv");
    load_choices();
    if (choice_path_ != path_) yields_.init(with_name("recent_yields.tsv"));
    load_base(with_name("personal_pairs_base.tsv"));
    std::vector<std::string> lines;
    if (!read_lines(path_, lines)) return;
    const int64_t now = now_sec();
    struct R { int64_t ts; std::string a, b; };
    std::vector<R> keep;
    std::vector<std::string> old;
    for (const auto & line : lines) {
        auto f = split_tab(line);
        if (f.size() == 3 && all_digits(f[0]) && !f[1].empty() && !f[2].empty()) {
            const int64_t ts = to_i64(f[0]);
            if (now - ts <= kWindow) keep.push_back({ts, f[1], f[2]});
            else old.push_back(line);
        }
    }
    const size_t first = keep.size() > kMaxRecords ? keep.size() - kMaxRecords : 0;
    for (size_t i = first; i < keep.size(); i++) bump(tbl_, keep[i].a, keep[i].b, 1, keep[i].ts, kTau);
    if (!old.empty() || keep.size() > kMaxRecords) {
        auto line_of = [](const R & r) { return std::to_string(r.ts) + "\t" + r.a + "\t" + r.b; };
        for (size_t i = 0; i < first; i++) old.push_back(line_of(keep[i]));
        if (archive_append(path_, old)) {
            const std::string tmp = path_ + ".tmp";
            std::string text;
            for (size_t i = first; i < keep.size(); i++) text += line_of(keep[i]) + "\n";
            std::FILE * out = std::fopen(tmp.c_str(), "wb");
            if (out) {
                std::fwrite(text.data(), 1, text.size(), out);
                std::fclose(out);
                replace_file(tmp, path_);
            }
        }
    }
}

void PersonalPairs::record_choice(const std::string & prev, const std::string & input, const std::string & word,
                                  double w, std::optional<int64_t> ts_opt) {
    std::lock_guard<std::mutex> lk(mu_);
    const int64_t ts = ts_opt ? *ts_opt : now_sec();
    if (choice_path_.empty() || !is_lower_alpha(input) || input.size() < 2 || input.size() > 24) return;
    if (!(pairs_usable(prev) && pairs_usable(word))) return;
    const std::string key = prev + "\1" + input;
    const std::string line = std::to_string(ts - ts % 60) + "\t" + prev + "\t" + input + "\t" + word + "\t" + fmt_g(w);
    yields_.seal();
    undo_choice_ = Undo{key, word, line, lookup(choices_, key, word), ts};
    choice_seq_++;
    bump(choices_, key, word, w, ts, kChoiceTau);
    append_text(choice_path_, line + "\n");
}

double PersonalPairs::choice_eff(const std::string & prev, const std::string & input, const std::string & word,
                                 std::optional<int64_t> now) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto rit = choices_.find(prev + "\1" + input);
    if (rit == choices_.end()) return 0;
    auto it = rit->second.find(word);
    if (it == rit->second.end()) return 0;
    const int64_t n = now ? *now : now_sec();
    return it->second.s * std::exp(std::min(0.0, static_cast<double>(it->second.t - n) / kChoiceTau));
}

void PersonalPairs::record(const std::string & text, std::optional<int64_t> ts_opt, bool no_pair) {
    std::lock_guard<std::mutex> lk(mu_);
    const int64_t ts = ts_opt ? *ts_opt : now_sec();
    undo_pair_.reset();   // 新的上屏：上一次的词对不再可撤回
    std::optional<std::string> pv;
    if (prev_text_ && ts - prev_ts_ <= kGap) pv = prev_text_;
    const bool single = pv && utf8_len(*pv) == 1 && utf8_len(text) == 1;
    if (!no_pair && pv && pairs_usable(*pv) && pairs_usable(text) && !single) {
        const std::string line = std::to_string(ts - ts % 60) + "\t" + *pv + "\t" + text;
        undo_pair_ = Undo{*pv, text, path_.empty() ? std::string() : line, lookup(tbl_, *pv, text), ts};
        bump(tbl_, *pv, text, 1, ts, kTau);
        if (!path_.empty()) append_text(path_, line + "\n");
    }
    prev_text_ = text;
    prev_ts_ = ts;
}

std::optional<PersonalPairs::Entry> PersonalPairs::lookup(const std::unordered_map<std::string, Row> & tbl,
                                                          const std::string & key, const std::string & word) {
    auto rit = tbl.find(key);
    if (rit == tbl.end()) return std::nullopt;
    auto it = rit->second.find(word);
    if (it == rit->second.end()) return std::nullopt;
    return it->second;
}

void PersonalPairs::undo_one(std::unordered_map<std::string, Row> & tbl, std::optional<Undo> & u,
                             const std::string & path, const std::string & word, int64_t max_age, int64_t now) {
    if (!u || u->word != word || now < u->ts || now - u->ts > max_age) return;
    if (u->before) {
        tbl[u->key][u->word] = *u->before;
    } else if (auto rit = tbl.find(u->key); rit != tbl.end()) {
        rit->second.erase(u->word);
        if (rit->second.empty()) tbl.erase(rit);
    }
    if (!u->line.empty()) remove_recent_line(path, u->line);
    u.reset();
}

void PersonalPairs::undo_last(const std::string & word, int64_t max_age, std::optional<int64_t> now) {
    std::lock_guard<std::mutex> lk(mu_);
    const int64_t n = now ? *now : now_sec();
    undo_one(tbl_, undo_pair_, path_, word, max_age, n);
    undo_one(choices_, undo_choice_, choice_path_, word, max_age, n);
    yields_.undo_last(word, max_age, n);
}

void PersonalPairs::record_selection(const std::optional<std::string> & prev, const std::string & input,
                                     const std::string & word, double w, const std::string & raw_top) {
    const uint64_t before = choice_seq();
    if (prev) record_choice(*prev, input, word, w);
    std::lock_guard<std::mutex> lk(mu_);
    if (raw_top.empty() || !yields_.record(input, raw_top, word, now_sec()) || choice_seq_ != before) return;
    choice_seq_++;
    undo_choice_.reset();                        // 是更早一次选词的，不能跟着这一次撤回
}

std::optional<YieldRival> PersonalPairs::rival(const std::string & input, const std::string & top) const {
    std::lock_guard<std::mutex> lk(mu_);
    return yields_.rival(input, top);
}

uint64_t PersonalPairs::choice_seq() const {
    std::lock_guard<std::mutex> lk(mu_);
    return choice_seq_;
}

void PersonalPairs::undo_choice(uint64_t seq) {
    std::lock_guard<std::mutex> lk(mu_);
    if (seq != choice_seq_) return;
    yields_.undo();
    if (!undo_choice_) return;
    const std::string word = undo_choice_->word;
    undo_one(choices_, undo_choice_, choice_path_, word, 0, undo_choice_->ts);
}

void PersonalPairs::seal() {
    std::lock_guard<std::mutex> lk(mu_);
    undo_pair_.reset();
}

std::optional<std::string> PersonalPairs::prev(std::optional<int64_t> now) const {
    std::lock_guard<std::mutex> lk(mu_);
    const int64_t n = now ? *now : now_sec();
    if (prev_text_ && n - prev_ts_ <= kGap) return prev_text_;
    return std::nullopt;
}

void PersonalPairs::reset(bool discard_undo) {
    std::lock_guard<std::mutex> lk(mu_);
    prev_text_.reset();
    if (discard_undo) {
        undo_pair_.reset();
        undo_choice_.reset();
        yields_.seal();
    }
}

double PersonalPairs::eff(const std::string & prev, const std::string & word, std::optional<int64_t> now) const {
    std::lock_guard<std::mutex> lk(mu_);
    double live = 0;
    auto rit = tbl_.find(prev);
    if (rit != tbl_.end()) {
        auto it = rit->second.find(word);
        if (it != rit->second.end()) {
            const int64_t n = now ? *now : now_sec();
            live = it->second.s * std::exp(std::min(0.0, static_cast<double>(it->second.t - n) / kTau));
        }
    }
    return live + base_count(prev, word);
}

void PersonalPairs::reset_all() {
    std::lock_guard<std::mutex> lk(mu_);
    tbl_.clear();
    prev_text_.reset();
    prev_ts_ = 0;
    inited_ = false;
    path_.clear();
    base_.clear();
    base_salt_.reset();
    choices_.clear();
    choice_path_.clear();
    undo_pair_.reset();
    undo_choice_.reset();
    yields_.clear();
}

}  // namespace suzu::logic
