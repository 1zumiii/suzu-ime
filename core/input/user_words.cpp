#include "input/user_words.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "input/flush_file.h"

namespace suzu::input {

namespace fs = std::filesystem;

namespace {

constexpr char kName[] = "# suzu-user-words ", kHeader[] = "# suzu-user-words 1";

uint32_t checksum(std::string_view s) {   // FNV-1a
    uint32_t h = 2166136261u;
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    return h;
}

std::string line_of(const WordKey & k, const UserWords::Record * r) {   // r 为空：这条已不存在
    char buf[96];
    if (r) std::snprintf(buf, sizeof buf, "\t%d\t%.9g\t%llu", r->c, r->d, static_cast<unsigned long long>(r->t));
    else std::snprintf(buf, sizeof buf, "\t-\t0\t0");
    std::string s = k.code + "\t" + k.text + buf;
    std::snprintf(buf, sizeof buf, "\t%08x\n", checksum(s));
    return s + buf;
}

constexpr char kDay[] = "#day";                  // 这样的行不是词：第二列是日期，时刻是这天的开头
std::string line_of_day(uint64_t t, int day) {
    const UserWords::Record r{0, 0, t};
    return line_of({kDay, std::to_string(day)}, &r);
}

double cooled(double d, uint64_t now, uint64_t then) {
    return now > then ? d * std::exp(-static_cast<double>(now - then) / 200) : d;
}

double probability(double u, double t, double d) {
    const double k = 1 / (1 - std::exp(-0.005));
    const double m = u * std::pow(1 - std::exp(-t / 10000), 10);
    return d < 20 ? m + (0.5 - m) * (d / k) : m + (1 - m) * (std::pow(4, d / k) - 1) / 3;
}

bool storable(const WordKey & k) {
    return !k.text.empty() && !k.code.empty() && k.code[0] != '#' &&
           (k.code + k.text).find_first_of("\t\r\n") == std::string::npos;
}

}  // namespace

bool UserWords::open(const std::string & path, std::string * err) {
    words_.clear();
    days_.clear();
    note_all();
    path_.clear();
    tick_ = 0;
    lines_ = skipped_ = 0;
    unsaved_ = unavailable_ = false;
    if (path.empty()) return true;
    auto fail = [&](const char * why) { unavailable_ = true; if (err) *err = why; return false; };
    std::error_code ec;
    const fs::path file = fs::u8path(path);
    bool untidy = false;                         // 末尾有半行，或换行被改成了 CRLF
    if (fs::exists(file, ec)) {
        std::ifstream in(file, std::ios::binary);
        if (!in) return fail("用户词文件无法读取");
        const std::string all((std::istreambuf_iterator<char>(in)), {});
        if (in.bad()) return fail("用户词文件读取中断");
        size_t at = all.find('\n');
        std::string head = all.substr(0, at);
        untidy = !all.empty() && all.back() != '\n';
        if (!head.empty() && head.back() == '\r') { head.pop_back(); untidy = true; }
        if (!all.empty() && head != kHeader) {
            // 更新的版本写的不动它。否则是首行坏了：后面每行自带校验，照样读
            if (head.rfind(kName, 0) == 0 && std::atoi(head.c_str() + sizeof kName - 1) > 1) return fail("用户词文件的格式或版本不受支持");
            skipped_++;
        }
        while (at != std::string::npos && ++at < all.size()) {
            const size_t end = all.find('\n', at);
            const std::string line = all.substr(at, end == std::string::npos ? end : end - at);
            at = end;
            lines_++;
            const size_t sum = line.rfind('\t');
            std::vector<std::string> f;
            if (sum != std::string::npos && std::strtoul(line.c_str() + sum + 1, nullptr, 16) == checksum(line.substr(0, sum))) {
                for (size_t b = 0; b <= sum;) {
                    const size_t e = std::min(line.find('\t', b), sum);
                    f.push_back(line.substr(b, e - b));
                    b = e + 1;
                }
            }
            if (f.size() != 5) { skipped_++; continue; }
            const WordKey k{f[0], f[1]};
            if (f[2] == "-") { words_.erase(k); continue; }
            Record r{std::atoi(f[2].c_str()), std::strtod(f[3].c_str(), nullptr), std::strtoull(f[4].c_str(), nullptr, 10)};
            if (k.code == kDay) { days_[r.t] = std::atoi(k.text.c_str()); continue; }
            tick_ = std::max(tick_, r.t);
            words_[k] = r;
        }
        if (!days_.empty()) {                    // 按天计数的：撤回的不算，只看每条最后的状态
            tick_ = days_.rbegin()->first - std::min<uint64_t>(days_.rbegin()->first, 1);   // 记的是这天第一条将用的时刻
            for (const auto & [k, r] : words_) tick_ = std::max(tick_, r.t);
        }
    } else if (ec) {
        return fail("用户词文件无法访问");
    }
    note_all();
    path_ = path;
    if (skipped_) {   // 有坏行：先留一份原样，再整理
        fs::copy_file(file, fs::u8path(path + ".damaged"), fs::copy_options::overwrite_existing, ec);
        if (ec) { path_.clear(); return fail("用户词文件有损坏，且无法备份"); }
    }
    // 整理不成（磁盘满、文件正被别的程序占用）：内容已经读进来了，照常使用，以后每次改动再试
    if (lines_ == 0 || skipped_ || untidy || lines_ > words_.size() * 2 + 1000) unsaved_ = !compact(err);
    return true;
}

bool UserWords::compact(std::string * err) {
    const fs::path file = fs::u8path(path_), tmp = fs::u8path(path_ + ".new");
    std::error_code ec;
    if (file.has_parent_path()) fs::create_directories(file.parent_path(), ec);
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << kHeader << '\n';
        for (const auto & [t, day] : days_) out << line_of_day(t, day);
        for (const auto & [k, r] : words_) out << line_of(k, &r);
        out.flush();
        out.close();
        if (!out || !flush_file(tmp)) { fs::remove(tmp, ec); if (err) *err = "用户词文件写入失败"; return false; }
    }
    fs::rename(tmp, file, ec);
    if (ec) { std::error_code ignored; fs::remove(tmp, ignored); if (err) *err = "用户词文件替换失败"; return false; }
    lines_ = words_.size() + days_.size();
    return true;
}

void UserWords::append(const std::string & lines) {
    if (path_.empty()) return;
    std::error_code ec;
    const fs::path file = fs::u8path(path_);
    // 上次没写成，末尾可能留着半行；文件被人删掉时也不能只写新的几行。两种情况都整份重写
    if (!unsaved_ && fs::file_size(file, ec) > 0 && !ec) {
        std::ofstream out(file, std::ios::binary | std::ios::app);
        out << lines;
        out.close();
        if (out) {
            lines_ += static_cast<size_t>(std::count(lines.begin(), lines.end(), '\n'));
            return;
        }
    }
    unsaved_ = true;
    save();
}

bool UserWords::save() {
    if (unsaved_ && compact(nullptr)) unsaved_ = false;
    return saved();
}

void UserWords::note(const WordKey & k) {
    if (k.code.find(' ') == std::string::npos || k.code.find('/') == std::string::npos) return;
    lettered_.insert(k.code);
    for (size_t b = 0; b < k.code.size();) {
        const size_t e = std::min(k.code.find(' ', b), k.code.size());
        if (k.code[b] == '/') letters_.insert(k.code.substr(b + 1, e - b - 1));
        b = e + 1;
    }
}

void UserWords::note_all() {
    lettered_.clear();
    letters_.clear();
    for (const auto & [k, r] : words_) if (r.c >= 0) note(k);
}

bool UserWords::lettered_in(const std::string & text, size_t from) const {
    return std::any_of(letters_.begin(), letters_.end(), [&](const std::string & s) { return text.find(s, from) != std::string::npos; });
}

void UserWords::put(const WordKey & k, const Record & r) { note(k); words_[k] = r; append(line_of(k, &r)); }
void UserWords::erase(const WordKey & k) { words_.erase(k); append(line_of(k, nullptr)); }

UserWords::Record UserWords::touch(const WordKey & k, int commits, Undo * u) {
    auto it = words_.find(k);
    const bool existed = it != words_.end();
    const Record before = existed ? it->second : Record{};
    Record r = before;
    tick_++;
    if (commits > 0) r.c = std::abs(r.c) + commits;
    r.d = (commits > 0 ? commits : 0.1) + cooled(r.d, tick_, r.t);
    r.t = tick_;
    if (u) u->items.push_back({k, existed, before, r});
    return r;
}

UserWords::Undo UserWords::learn(const WordKey & whole, const std::vector<WordKey> & parts) {
    Undo u;
    if (!storable(whole)) return u;
    const bool warm = parts.size() > 1 && std::any_of(parts.begin(), parts.end(), [](const WordKey & k) {
        return k.code.find(' ') != std::string::npos;
    });
    std::string lines;
    auto add = [&](const WordKey & k, int commits) {
        const Record r = touch(k, commits, &u);
        words_[k] = r;
        note(k);
        lines += line_of(k, &r);
    };
    if (warm) for (const auto & k : parts) if (storable(k)) {
        auto it = words_.find(k);
        if (it == words_.end() || it->second.c >= 0) add(k, 0);   // 已删除的词不因出现在长句里而改变
    }
    add(whole, 1);
    append(lines);
    return u;
}

void UserWords::trim(size_t keep) {
    if (words_.size() <= keep + keep / 10) return;
    std::vector<uint64_t> at;
    for (const auto & [k, r] : words_) if (r.c >= 0) at.push_back(r.t);
    if (at.size() < keep + std::max<size_t>(keep / 10, 1)) return;   // 上面的数目连删除记录也算在内，这里只看在用的
    const auto cut = at.begin() + static_cast<std::ptrdiff_t>(at.size() - keep);
    std::nth_element(at.begin(), cut, at.end());
    const uint64_t oldest = *cut;
    for (auto it = words_.begin(); it != words_.end();) it = it->second.c >= 0 && it->second.t < oldest ? words_.erase(it) : std::next(it);
    note_all();
    if (!path_.empty()) { unsaved_ = true; save(); }
}

void UserWords::on(int day) {
    if (!days_.empty() && days_.rbegin()->second == day) return;
    days_[tick_ + 1] = day;
    append(line_of_day(tick_ + 1, day));
}

int UserWords::day_of(uint64_t t) const {
    const auto it = days_.upper_bound(t);
    return it == days_.begin() ? 0 : std::prev(it)->second;
}

std::map<int, uint64_t> UserWords::activity() const {
    std::map<int, uint64_t> out;
    for (auto it = days_.begin(); it != days_.end(); ++it) {
        const auto next = std::next(it);
        const uint64_t end = next == days_.end() ? tick_ + 1 : next->first;
        if (end > it->first) out[it->second] += end - it->first;
    }
    return out;
}

void UserWords::clear() {
    words_.clear();
    days_.clear();
    note_all();
    if (!path_.empty()) { unsaved_ = true; save(); }
}

void UserWords::ban(const WordKey & k) {
    if (forget(k) || !storable(k) || words_.count(k)) return;
    put(k, {-1, 0, ++tick_});
}

void UserWords::revert(const Undo & u) {
    for (auto i = u.items.rbegin(); i != u.items.rend(); ++i) {
        auto it = words_.find(i->key);
        if (it == words_.end()) continue;
        Record & now = it->second;
        if (now.t == i->after.t && now.c == i->after.c) {
            if (i->existed) put(i->key, i->before); else erase(i->key);
        } else if (now.c > 0 && i->after.c > std::max(i->before.c, 0)) {   // 之后又有别的改动：只扣回这一次
            Record r = now;
            r.c -= i->after.c - std::max(i->before.c, 0);
            r.d = std::max(0.0, r.d - cooled(1, now.t, i->after.t));
            put(i->key, r);
        }
        if (!days_.empty() && i->after.t == tick_) tick_--;   // 按天计数的，这次不算。用户词的时刻要与同步的快照比先后，不能倒退
    }
}

size_t UserWords::forget(const std::vector<WordKey> & keys) {
    std::string lines;
    size_t n = 0;
    for (const auto & k : keys) {
        const auto it = words_.find(k);
        if (it == words_.end() || it->second.c < 0) continue;
        Record & r = it->second;
        if (n++ == 0) tick_++;                   // 一批只走一步，不当成学了很多次
        r.c = -(std::abs(r.c) + 1);              // 次数加一，合并时才压得过别的设备上同次数的旧状态
        r.d = cooled(r.d, tick_, r.t);
        r.t = tick_;
        lines += line_of(k, &r);
    }
    if (n) append(lines);
    return n;
}

bool UserWords::restore(const WordKey & k) {
    auto it = words_.find(k);
    if (it == words_.end() || it->second.c >= 0) return false;
    Record r = it->second;
    tick_++;
    r.c = std::abs(r.c) + 1;
    r.d = cooled(r.d, tick_, r.t);
    r.t = tick_;
    put(k, r);
    return true;
}

void UserWords::merge(const std::vector<Entry> & entries, uint64_t tick) {
    const uint64_t now = std::max(tick_, tick), shift = now - tick_;
    bool changed = shift != 0;
    if (words_.empty()) {                        // 整份搬过来，数值原样保留
        for (const auto & e : entries) if (storable(e.key)) changed = words_.insert({e.key, e.rec}).second || changed;
        tick_ = now;
    } else {
        // 时刻跟上对方时，本机的词一起后移：对方多打了多少字，不该让本机的词跟着变冷
        if (shift) for (auto & [k, r] : words_) r.t += shift;
        tick_ = now;
        for (const auto & e : entries) {
            if (!storable(e.key)) continue;
            const uint64_t age = tick > e.rec.t ? tick - e.rec.t : 0;
            const auto it = words_.find(e.key);
            if (it == words_.end()) {
                words_.insert({e.key, {e.rec.c, e.rec.d, now - age}});
                changed = true;
                continue;
            }
            Record & r = it->second;
            // 次数相同而一边已删除：以删除为准。再打一次或恢复，次数会更大，又会回来
            const bool more = std::abs(e.rec.c) > std::abs(r.c) || (e.rec.c < 0 && e.rec.c == -r.c);
            // 对方用得更多，才是这边不知道的使用，热度取高的。次数不比这边多时，对方看着热只是因为那边打字少、还没冷下来
            const bool hotter = std::abs(e.rec.c) > std::abs(r.c) && cooled(e.rec.d, now, now - age) > cooled(r.d, now, r.t) * (1 + 1e-8);
            if (more) r.c = e.rec.c;             // 次数带着“已删除”的符号一起取
            if (hotter) { r.d = e.rec.d; r.t = now - age; }   // 原样取对方的数值，两边以后不再当成有差别
            changed = changed || more || hotter;
        }
    }
    note_all();
    if (changed && !path_.empty()) { unsaved_ = true; save(); }
}

int UserWords::count(std::string_view text) const {
    int n = 0;
    for (const auto & [k, r] : words_) if (k.text == text) n += std::max(r.c, 0);
    return n;
}

bool UserWords::has_prefix(const std::string & code) const {
    auto it = words_.lower_bound({code, ""});
    if (it != words_.end() && it->first.code == code) return true;
    const std::string next = code + " ";
    it = words_.lower_bound({next, ""});
    return it != words_.end() && it->first.code.compare(0, next.size(), next) == 0;
}

void UserWords::lookup(const std::string & code, std::vector<Hit> * out) const {
    for (auto it = words_.lower_bound({code, ""}); it != words_.end() && it->first.code == code; ++it)
        if (it->second.c >= 0) out->push_back({it->first.text, weight(it->second)});
}

void UserWords::next(const std::string & head, const std::function<void(const std::string &)> & f) const {
    for (auto it = words_.lower_bound({head, ""}); it != words_.end() && it->first.code.compare(0, head.size(), head) == 0;) {
        const std::string part = it->first.code.substr(head.size(), it->first.code.find(' ', head.size()) - head.size());
        f(part);
        it = words_.lower_bound({head + part + '!', ""});   // 空格之后的第一个字符：跳过同一段的
    }
}

void UserWords::extend(const std::string & code, const std::function<void(const WordKey &, double)> & f) const {
    const std::string next = code + " ";
    for (auto it = words_.lower_bound({next, ""}); it != words_.end() && it->first.code.compare(0, next.size(), next) == 0; ++it)
        if (it->second.c >= 0) f(it->first, weight(it->second));
}

void UserWords::starting(const std::string & head, const std::function<void(const WordKey &, const Record &, double)> & f) const {
    for (auto it = words_.lower_bound({head, ""}); it != words_.end() && it->first.code.compare(0, head.size(), head) == 0; ++it) f(it->first, it->second, weight(it->second));
}

double UserWords::weight(const Record & r) const {
    const double now = static_cast<double>(std::max<uint64_t>(tick_, 1));
    const double p = probability(r.c / now, now, cooled(r.d, tick_, r.t));
    return std::max(floor_, std::log(p > 0 ? p : DBL_EPSILON));
}

}  // namespace suzu::input
