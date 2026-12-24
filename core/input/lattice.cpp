#include "input/lattice.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace suzu::input {

namespace { char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; } }

float Dictionary::prior(uint32_t w) const {
    return std::log(std::max(static_cast<float>(lex_.word_freq(w)), opt_.min_freq)) - opt_.log_total;
}

std::string Dictionary::code(const std::vector<uint16_t> & syllables) const {
    std::string s;
    for (uint16_t id : syllables) { if (!s.empty()) s += ' '; s += lex_.syllable(id); }
    return s;
}

std::string Dictionary::code(const WordGroup & g, std::string_view text) const {
    if (!g.code.empty()) return g.code;
    if (!g.syllables.empty()) return code(g.syllables);
    std::string s = "/" + std::string(text);
    for (char & c : s) c = lower(c);
    return s;
}

Typed Dictionary::typed(const WordGroup & g) const {
    Typed t;
    if (g.match > Match::Fuzzy) return t;      // 简拼、没打完、误触：看不出每个音节是不是打对了
    for (uint16_t id : g.syllables) t.syllables.push_back(lex_.syllable(id));
    for (uint8_t i = 0; i < logic::spelling::kPairs; i++) if (g.pairs >> i & 1) t.slips.push_back(i);
    return t;
}

struct Dictionary::Walk {
    const SyllableGraph & g;
    const std::string & raw;
    const LatticeOptions & opt;
    Lattice & lat;
    uint32_t begin = 0;
    std::string code;
    std::vector<uint16_t> syls;
    int repairs = 0;
};

void Dictionary::walk(Walk & w, uint32_t at, WordIndex::Range r, bool in_user, float cost, float slip, Match match, uint32_t pairs) const {
    if (in_user) letters(w, at, cost, slip, match, pairs);
    WordIndex::SyllableSet after;
    const bool known = lex_.next_syllables(r, &after);
    for (const auto & e : w.g.out[at]) {
        const Match worst = std::max(match, e.match);
        const float slips = slip + (e.match >= Match::Fuzzy && e.match <= Match::Repair ? e.cost : 0.f);
        w.repairs += e.match == Match::Repair;
        // 往下走一个音节；词库和用户词里都没有这样开头的就不再走
        const auto step = [&](uint16_t s, WordIndex::Range from, bool from_user, auto && then) {
            const size_t mark = w.code.size();
            const auto next = from.empty() ? from : lex_.descend(from, s);
            bool user = false;
            if (from_user) {
                if (!w.code.empty()) w.code += ' ';
                w.code += lex_.syllable(s);
                user = user_.has_prefix(w.code) || (phrases_ && phrases_->has_prefix(w.code));
            }
            if (!next.empty() || user) {
                w.syls.push_back(s);
                then(next, user);
                w.syls.pop_back();
            }
            w.code.resize(mark);
        };
        const auto arrive = [&](WordIndex::Range next, bool user) {
            WordGroup x;
            x.words = lex_.words(next);
            if (user) user_.lookup(w.code, &x.user);
            if (user && phrases_) {
                std::vector<UserWords::Hit> more;
                phrases_->lookup(w.code, &more);
                for (auto & h : more) {
                    const auto * own = user_.find({w.code, h.text});
                    if (!own || own->c >= 0) x.user.push_back(std::move(h));
                }
            }
            if (x.words.count || !x.user.empty()) {
                x.begin = w.begin;
                x.end = e.end;
                x.syllables = w.syls;
                x.cost = cost + e.cost;
                x.slip = slips;
                x.match = worst;
                x.pairs = pairs | e.pairs;
                x.repaired = w.repairs > 0;
                if (w.code.find('/') != std::string::npos) { x.code = w.code; w.lat.lettered = true; }
                w.lat.out[w.begin].push_back(std::move(x));
            }
            if (e.end < w.g.reach) walk(w, e.end, next, user, cost + e.cost, slips, worst, pairs | e.pairs);
            else {
                if (user) letters(w, e.end, cost + e.cost, slips, worst, pairs | e.pairs);
                if (w.begin == w.g.start && !w.repairs) extend(w, next, user, cost + e.cost, slips, worst);
            }
        };
        for (uint16_t s : e.syllables) {
            if (!in_user && known && !(after[s / 64] >> (s % 64) & 1)) continue;   // 词库里没有接这个音节的
            if (e.next.empty()) step(s, r, in_user, arrive);
            else step(s, r, in_user, [&](WordIndex::Range next, bool user) { for (uint16_t t : e.next) step(t, next, user, arrive); });
        }
        w.repairs -= e.match == Match::Repair;
    }
}

// 短语接下来是一段字母（傻子小 o）：与原码逐个字母对
void Dictionary::letters(Walk & w, uint32_t at, float cost, float slip, Match match, uint32_t pairs) const {
    if (!phrases_ || at >= w.raw.size()) return;
    const std::string head = w.code.empty() ? "/" : w.code + " /";
    phrases_->next(head, [&](const std::string & part) {
        if (part.empty() || part.size() > w.raw.size() - at) return;
        for (size_t i = 0; i < part.size(); i++) if (lower(w.raw[at + i]) != part[i]) return;
        uint32_t end = at + static_cast<uint32_t>(part.size());
        while (end < w.raw.size() && w.raw[end] == '\'') end++;
        if (end > w.g.reach) return;
        const size_t mark = w.code.size();
        w.code = head + part;
        WordGroup x;
        phrases_->lookup(w.code, &x.user);
        if (!x.user.empty() && !w.syls.empty()) {
            x.begin = w.begin;
            x.end = end;
            x.syllables = w.syls;
            x.cost = cost;
            x.slip = slip;
            x.match = match;
            x.pairs = pairs;
            x.repaired = w.repairs > 0;
            x.code = w.code;
            w.lat.lettered = true;
            w.lat.out[w.begin].push_back(std::move(x));
        }
        if (end < w.g.reach) walk(w, end, {}, true, cost, slip, match, pairs);
        else letters(w, end, cost, slip, match, pairs);
        w.code.resize(mark);
    });
}

void Dictionary::extend(Walk & w, WordIndex::Range r, bool in_user, float cost, float slip, Match match) const {
    constexpr size_t kScan = 4000;
    if (match >= Match::Completion || static_cast<int>(w.syls.size()) < w.opt.min_typed || w.opt.continuations <= 0) return;
    auto & more = w.lat.more;
    auto offer = [&](std::string text, float score, auto && syllables) {
        auto same = std::find_if(more.begin(), more.end(), [&](const Continuation & c) { return c.text == text; });
        if (same != more.end()) { if (same->score >= score) return; more.erase(same); }
        if (more.size() >= static_cast<size_t>(w.opt.continuations) && more.back().score >= score) return;
        Continuation c;
        c.group = {w.begin, w.g.reach, syllables(), cost, slip, Match::Completion, 0, false, {}, {}};
        c.text = std::move(text);
        c.score = score;
        more.insert(std::upper_bound(more.begin(), more.end(), c, [](const auto & a, const auto & b) { return a.score > b.score; }), std::move(c));
        if (more.size() > static_cast<size_t>(w.opt.continuations)) more.pop_back();
    };
    if (r.end - r.begin <= kScan)
        lex_.each_word(r, [&](const std::vector<uint16_t> & syls, uint32_t word) {
            if (syls.size() == w.syls.size()) return;
            const float score = prior(word) + cost;
            if (more.size() >= static_cast<size_t>(w.opt.continuations) && more.back().score >= score) return;
            offer(lex_.word_text(word), score, [&] { return syls; });
        });
    if (in_user)
        user_.extend(w.code, [&](const WordKey & k, double weight) {
            std::vector<uint16_t> syls;
            for (size_t b = 0; b < k.code.size();) {
                const size_t e = std::min(k.code.find(' ', b), k.code.size());
                const int id = lex_.syllable_id(k.code.substr(b, e - b));
                if (id < 0) return;
                syls.push_back(static_cast<uint16_t>(id));
                b = e + 1;
            }
            offer(k.text, static_cast<float>(weight) + cost, [&] { return syls; });
        });
}

std::vector<Latin> Dictionary::letters(const std::string & raw, uint32_t from, const Spelling & spelling) const {
    std::vector<Latin> found;
    std::string low = raw;
    for (char & c : low) c = lower(c);
    if (!phrases_ || !phrases_->lettered_in(low, from)) return found;
    const auto syllables = spelling.whole(raw);
    if (syllables.empty()) return found;
    const auto & codes = phrases_->lettered();
    const auto starts = [&](const std::string & head) {
        const auto it = codes.lower_bound(head);
        return it != codes.end() && it->compare(0, head.size(), head) == 0;
    };
    std::string code;
    const std::function<void(uint32_t)> go = [&](uint32_t at) {
        const size_t mark = code.size();
        const std::string gap = mark ? " " : "";
        for (const auto & e : syllables[at])
            for (uint16_t s : e.syllables) {
                code += gap + lex_.syllable(s) + " ";
                const bool on = starts(code);
                code.pop_back();
                if (on) go(e.end);
                code.resize(mark);
            }
        const std::string head = code + gap + "/";
        for (auto it = codes.lower_bound(head); it != codes.end() && it->compare(0, head.size(), head) == 0;) {
            const std::string part = it->substr(head.size(), it->find(' ', head.size()) - head.size());
            uint32_t end = at + static_cast<uint32_t>(part.size());
            if (low.compare(at, part.size(), part) == 0) {
                while (end < raw.size() && raw[end] == '\'') end++;
                if (std::none_of(found.begin(), found.end(), [&](const Latin & l) { return l.begin == at && l.end == end; })) found.push_back({at, end, {}, 0.f, false});
                code = head + part;
                go(end);
                code.resize(mark);
            }
            it = codes.lower_bound(head + part + '!');
        }
    };
    for (uint32_t p = from; p < raw.size(); p++) go(p);
    return found;
}

Lattice Dictionary::build(SyllableGraph graph, const std::string & raw, const LatticeOptions & opt) const {
    Lattice lat;
    lat.graph = std::move(graph);
    lat.out.resize(lat.graph.out.size());
    Walk w{lat.graph, raw, opt, lat, 0, {}, {}};
    for (uint32_t p = lat.graph.start; p <= lat.graph.reach; p++) {
        if (lat.graph.out[p].empty() && p < lat.graph.reach) continue;
        w.begin = p;
        walk(w, p, lex_.all_codes(), true, 0.f, 0.f, Match::Exact, 0);
    }
    return lat;
}

namespace {

struct Beam {
    std::vector<const PathNode *> paths;   // 按当前总分降序
    const PathNode * safe = nullptr;       // 基础分最高的一条，评分器剪不掉它
};

size_t history_key(const PathNode * n, int words) {
    size_t h = 1469598103934665603ull & ~size_t{0};
    for (; n && n->group && words != 0; n = n->prev, words--)
        h = (h ^ std::hash<std::string_view>{}(n->text)) * static_cast<size_t>(1099511628211ull);
    return h;
}

}  // namespace

SearchResult search(const Dictionary & dict, const Lattice & lat, std::string_view context, PathScorer * scorer,
                    const SearchOptions & opt, const std::function<bool()> & expired) {
    SearchResult result;
    const auto & g = lat.graph;
    if (g.reach <= g.start) return result;
    const WordIndex & lex = dict.lexicon();
    std::deque<PathNode> nodes;            // 地址稳定
    std::deque<std::string> texts;
    std::unordered_map<uint32_t, std::string_view> text_of;
    auto word_text = [&](uint32_t w) {
        auto [it, fresh] = text_of.try_emplace(w);
        if (fresh) { texts.push_back(lex.word_text(w)); it->second = texts.back(); }
        return it->second;
    };
    std::vector<Beam> beams(g.reach + 1);
    nodes.push_back({});
    beams[g.start].paths = {&nodes.front()};
    beams[g.start].safe = &nodes.front();

    bool active = scorer != nullptr;
    auto total = [&](const PathNode * n) { return n->base + (active ? n->extra : 0.0); };
    auto better = [&](const PathNode * a, const PathNode * b) { return total(a) > total(b); };
    auto drop = [&] {
        active = false;
        result.degraded = true;
        for (auto & b : beams) std::stable_sort(b.paths.begin(), b.paths.end(), better);
    };
    const size_t width = static_cast<size_t>(std::max(1, opt.beam));

    struct Word { const WordGroup * group; std::string_view text; float score; uint32_t id; };   // text 为空：系统词 id，还没取文字
    std::vector<Word> words;
    std::vector<PathScorer::Request> reqs;
    std::vector<float> extra;
    for (uint32_t p = g.start; p < g.reach; p++) {
        Beam & from = beams[p];
        if (!from.safe) continue;
        if (active && expired && expired()) drop();
        if (std::find(from.paths.begin(), from.paths.end(), from.safe) == from.paths.end()) from.paths.push_back(from.safe);
        words.clear();
        for (const auto & w : lat.out[p]) {
            const size_t cap = static_cast<size_t>(opt.homophones);
            for (const auto & u : w.user) words.push_back({&w, u.text, static_cast<float>(u.weight) + w.cost + dict.options().word_penalty, 0});
            for (uint32_t i = 0; i < w.words.count && i < cap; i++)
                words.push_back({&w, {}, dict.prior(w.words.begin + i) + w.cost + dict.options().word_penalty, w.words.begin + i});
        }
        const size_t span = static_cast<size_t>(std::max(1, opt.span_words));
        if (words.size() > span) {               // 每个终点各留分数最高的若干个
            std::stable_sort(words.begin(), words.end(), [](const Word & a, const Word & b) { return a.group->end < b.group->end; });
            size_t kept = 0;
            for (size_t i = 0, j; i < words.size(); i = j) {
                for (j = i; j < words.size() && words[j].group->end == words[i].group->end;) j++;
                const size_t n = std::min(span, j - i);
                const auto at = words.begin() + static_cast<std::ptrdiff_t>(i);
                if (n < j - i)
                    std::nth_element(at, at + static_cast<std::ptrdiff_t>(n), words.begin() + static_cast<std::ptrdiff_t>(j),
                                     [](const Word & a, const Word & b) { return a.score > b.score; });
                for (size_t k = 0; k < n; k++) words[kept++] = words[i + k];
            }
            words.resize(kept);
        }
        for (auto & w : words) if (w.text.empty()) w.text = word_text(w.id);
        reqs.clear();
        for (const PathNode * prev : from.paths)
            for (const auto & w : words) reqs.push_back({prev, w.group, w.text, w.group->end == g.reach});
        extra.assign(reqs.size(), 0.f);
        if (active && !reqs.empty() && !scorer->score(context, reqs, extra.data())) {
            std::fill(extra.begin(), extra.end(), 0.f);
            drop();
        }
        const int history = active ? scorer->history() : 0;
        for (size_t i = 0; i < reqs.size(); i++) {
            const PathNode * prev = reqs[i].prev;
            if (!prev->group && reqs[i].last) result.best_word = std::max(result.best_word, double(words[i].score));
            const Word & w = words[i % words.size()];
            PathNode n{prev, w.group, w.text, prev->base + w.score, prev->extra + extra[i]};
            Beam & to = beams[w.group->end];
            const bool safest = !to.safe || n.base > to.safe->base;
            const bool full = to.paths.size() >= width;
            const bool fits = !full || total(&n) > total(to.paths.back());
            if (!safest && !fits) continue;
            nodes.push_back(n);
            const PathNode * node = &nodes.back();
            if (safest) to.safe = node;
            if (!fits) continue;
            // 最后一格要留下不同的句子，不能按历史合并；其余位置只合并对后文没有区别的路径
            const int depth = w.group->end == g.reach ? -1 : history;
            const size_t key = history_key(node, depth);
            auto same = depth == 0 ? to.paths.end() : std::find_if(to.paths.begin(), to.paths.end(), [&](const PathNode * o) {
                return history_key(o, depth) == key;
            });
            if (same != to.paths.end()) {
                if (!better(node, *same)) continue;
                to.paths.erase(same);
            }
            to.paths.insert(std::upper_bound(to.paths.begin(), to.paths.end(), node, better), node);
            if (to.paths.size() > width) to.paths.pop_back();
        }
    }

    auto & last = beams[g.reach];
    if (last.safe && std::find(last.paths.begin(), last.paths.end(), last.safe) == last.paths.end()) last.paths.push_back(last.safe);
    std::stable_sort(last.paths.begin(), last.paths.end(), better);
    std::unordered_set<std::string> seen;
    for (const PathNode * n : last.paths) {
        if (static_cast<int>(result.sentences.size()) >= opt.sentences) break;
        Sentence s;
        s.score = total(n);
        s.base = n->base;
        for (; n->group; n = n->prev) s.parts.push_back({std::string(n->text), n->group});
        if (s.parts.size() < 2) continue;
        std::reverse(s.parts.begin(), s.parts.end());
        for (const auto & part : s.parts) s.text += part.text;
        if (seen.insert(s.text).second) result.sentences.push_back(std::move(s));
    }
    return result;
}

}  // namespace suzu::input
