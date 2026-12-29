// 英文词打错一键的纠正：meetign → meeting，wozaikaimeetign → 我在开meeting。
// 只在编码怎么都读不通时才猜，而且只猜一处：能读成拼音（末尾没打完也算）、本来就是英文词、英文词还没打完的都不动。
#include <algorithm>
#include <string_view>

#include "session/tables.h"

namespace suzu::session {

namespace {

using input::TextTable;

constexpr uint32_t kMinLetters = 5;              // 再短的词改一键就能变成另一个词
constexpr uint32_t kMaxLetters = 24;
constexpr size_t kShown = 2;                     // 单独打一个词时最多给几种猜法
// 键盘上挨着的键，下标为字母
constexpr std::string_view kNear[26] = {"qwsz", "vghn", "xdfv", "serfcx", "wrsd", "drtgvc", "ftyhbv", "gyujnb", "uojk", "huikmn", "jiolm", "kop", "njk",
                                        "bhjm", "ipkl", "ol", "wa", "etdf", "awedxz", "ryfg", "yihj", "cfgb", "qeas", "zsdc", "tugh", "asx"};

bool small(char c) { return c >= 'a' && c <= 'z'; }
bool near_key(char a, char b) { return a == b || kNear[a - 'a'].find(b) != std::string_view::npos; }

struct Guess {
    uint32_t end = 0, word = 0;                  // 编码里到哪里为止；词典里第几条
    float cost = 0.f;                            // 越小越像
};

// 从 from 起的一段恰好错一键时可能是哪些词。stop(e) 为真的位置才能是词尾
template <class Stop> std::vector<Guess> guess(const TextTable & t, std::string_view code, uint32_t from, Stop && stop) {
    std::vector<Guess> out;
    const uint32_t n = static_cast<uint32_t>(code.size());
    // 已经错过一键：此后要一字不差
    const auto follow = [&](TextTable::Range r, uint32_t at, uint32_t depth, float cost) {
        for (;; at++, depth++) {
            if (at - from >= kMinLetters && depth >= kMinLetters && stop(at))
                if (const auto hit = t.exact(r, depth); !hit.empty()) {
                    const auto same = std::find_if(out.begin(), out.end(), [&](const Guess & g) { return g.end == at && g.word == hit.begin; });
                    if (same == out.end()) out.push_back({at, hit.begin, cost});
                    else same->cost = std::min(same->cost, cost);
                }
            if (at >= n || at - from >= kMaxLetters) return;
            r = t.narrow(r, depth, code.substr(at, 1));
            if (r.empty()) return;
        }
    };
    const auto step = [&](TextTable::Range r, uint32_t depth, std::string_view put, uint32_t at, float cost) {
        r = t.narrow(r, depth, put);
        if (!r.empty()) follow(r, at, depth + static_cast<uint32_t>(put.size()), cost);
    };
    TextTable::Range r = t.all();
    for (uint32_t p = from; p <= n && p - from < kMaxLetters && !r.empty(); p++) {
        const uint32_t depth = p - from;
        const float head = depth ? 0.f : 1.f;    // 很少有人第一个字母就打错
        if (p + 1 < n && code[p] != code[p + 1]) step(r, depth, std::string{code[p + 1], code[p]}, p + 2, head);
        if (depth) for (char c = 'a'; c <= 'z'; c++) step(r, depth, {&c, 1}, p, 1.f);                               // 少打一键
        if (p == n) break;
        for (char c : kNear[code[p] - 'a']) step(r, depth, {&c, 1}, p + 1, 1.f + head);
        if (depth && (near_key(code[p], code[p - 1]) || (p + 1 < n && near_key(code[p], code[p + 1])))) follow(r, p + 1, depth, 1.f);   // 多打一键
        r = t.narrow(r, depth, code.substr(p, 1));
    }
    return out;
}

}  // namespace

bool Tables::common(uint32_t word) const { return !common_ || !common_->equal(english_->key(word)).empty(); }

// 不当作目标的词。更像拼音的（women）：打错的多半是拼音；要靠单个字母的音节才读得通的（me|e|ting）、碰巧能拆开的长词（can|di|da|te）不算。
// 人名地名（Dewey）：真要打会大写开头；常用的（Google、Monday）、中间也有大写的（GitHub）不算
bool Tables::unlikely(uint32_t word) const {
    const std::string key(english_->key(word));
    if (key.size() <= 6 && pinyin(key, 2)) return true;
    if (common(word)) return false;
    const auto same = english_->equal(key);
    for (uint32_t i = same.begin; i < same.end; i++) {
        const std::string_view v = english_->value(i);
        if (v[0] < 'A' || v[0] > 'Z' || !std::all_of(v.begin() + 1, v.end(), small)) return false;
    }
    return true;
}

bool Tables::inflected(std::string_view code) const {
    for (const std::string_view tail : {"s", "es", "d", "ed", "ing", "er", "ers", "ly"}) {
        if (code.size() < tail.size() + 3 || code.substr(code.size() - tail.size()) != tail) continue;
        const std::string stem(code.substr(0, code.size() - tail.size()));
        if (!english_->equal(stem).empty() || (tail == "ing" && !english_->equal(stem + "e").empty())) return true;
    }
    return false;
}

// 末尾可以是一个没打完的音节。ends[i]：从 i 起能一直读到末尾
std::vector<char> Tables::readable(const std::string & code) const {
    const size_t n = code.size();
    std::vector<char> ends(n + 1, 0);
    ends[n] = 1;
    for (size_t i = n; i-- > 0;) {
        if (code[i] == '\'') { ends[i] = ends[i + 1]; continue; }
        for (size_t e = i + 1; !ends[i] && e <= n && e - i <= longest_; e++) ends[i] = ends[e] && syllables_.count(code.substr(i, e - i));
        ends[i] = ends[i] || heads_.count(code.substr(i));
    }
    return ends;
}

std::vector<input::Extra> Tables::fixed_words(const std::string & code) const {
    std::vector<input::Extra> out;
    if (!english_ || code.size() < kMinLetters || code.size() > kMaxLetters || !std::all_of(code.begin(), code.end(), small)) return out;
    if (!english_->prefix(code).empty() || (mixed_ && !mixed_->prefix(code).empty()) || readable(code)[0]) return out;
    if (inflected(code)) return out;
    auto found = guess(*english_, code, 0, [&](uint32_t e) { return e == code.size(); });
    found.erase(std::remove_if(found.begin(), found.end(), [&](const Guess & g) { return unlikely(g.word); }), found.end());
    for (auto & g : found) if (!common(g.word)) g.cost += fix_.rare;
    std::stable_sort(found.begin(), found.end(), [](const Guess & a, const Guess & b) { return a.cost < b.cost; });
    const bool unsure = found.size() > 1 && found[1].cost - found[0].cost < 1.f;
    const auto add = [&](std::string text, std::string key, input::Candidate::Kind kind, float slip) {
        input::Extra e;
        e.place = input::Extra::Place::Fixed;
        e.cand.kind = kind;
        e.cand.slip = slip;
        e.cand.word = {"/" + std::move(key), text};
        e.cand.parts = {e.cand.word};
        e.cand.text = std::move(text);
        out.push_back(std::move(e));
    };
    for (size_t i = 0; i < found.size() && i < kShown; i++)
        add(std::string(english_->value(found[i].word)), std::string(english_->key(found[i].word)), input::Candidate::Kind::Table,
            -(fix_.slip + found[i].cost + (unsure ? fix_.unsure : 0.f)));
    // 也可能是词典里没有的名字：原样留一个，选过以后就当作认识的词
    if (!out.empty()) add(code, code, input::Candidate::Kind::TableMore, 0.f);
    return out;
}

std::vector<input::Latin> Tables::fixed_latin(const std::string & code, uint32_t from) const {
    std::vector<input::Latin> out;
    const uint32_t n = static_cast<uint32_t>(code.size());
    if (!english_ || from >= n || n - from <= kMinLetters || !std::all_of(code.begin() + from, code.end(), [](char c) { return small(c) || c == '\''; })) return out;
    const std::vector<char> right = readable(code);
    if (right[from]) return out;
    std::vector<char> left(n + 1, 0);            // 从开头到这里都是打全的音节
    left[from] = 1;
    for (uint32_t i = from; i < n; i++) {
        if (!left[i]) continue;
        if (code[i] == '\'') { left[i + 1] = 1; continue; }
        for (uint32_t e = i + 1; e <= n && e - i <= longest_; e++) if (syllables_.count(code.substr(i, e - i))) left[e] = 1;
    }
    for (uint32_t b = from; b + kMinLetters <= n; b++) {
        if (!left[b] || !small(code[b])) continue;
        const uint32_t stop = static_cast<uint32_t>(std::min(code.find('\'', b), code.size()));
        for (const auto & g : guess(*english_, std::string_view(code).substr(0, stop), b, [&](uint32_t e) { return right[e] && !(b == from && e == n); })) {
            // 还没打完的英文词不猜
            const std::string typed = code.substr(b, g.end - b);
            if (unlikely(g.word)) continue;
            if (inflected(typed) || (g.end == n && !english_->prefix(typed).empty())) continue;
            const float cost = g.cost + (common(g.word) ? 0.f : fix_.rare);
            const float score = latin_.lower + latin_.lower_letter * static_cast<float>(g.end - b) - fix_.slip - cost;
            out.push_back({b, g.end, std::string(english_->value(g.word)), score, false, -(fix_.slip + cost)});
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const input::Latin & a, const input::Latin & b) { return a.score > b.score; });
    if (out.size() > 4) out.resize(4);
    return out;
}

}  // namespace suzu::session
