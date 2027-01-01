// 会话的查询部分：由词图得到候选、排定拼音之外的候选、对读音、切音节
#include "input/session.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace suzu::input {

namespace {

// 从头到尾都是打全的音节与认识的英文。英文旁边单个字母的音节（lab|e|o）不算，多半是没认出来的零头
bool reads_whole(const SyllableGraph & g, uint32_t end) {
    enum : uint8_t { kPlain = 1, kLatin = 2, kLone = 4 };
    std::vector<uint8_t> at(g.out.size() + 1, 0);
    at[g.start] = kPlain;
    for (uint32_t p = g.start; p < end && p < g.out.size(); p++) {
        if (!at[p]) continue;
        for (const auto & e : g.out[p]) {
            if (e.syllables.empty()) { if (at[p] & (kPlain | kLatin)) at[e.end] |= kLatin; }
            else if (e.match > Match::Fuzzy) continue;
            else if (e.end - p > 1) at[e.end] |= kPlain;
            else if (at[p] & (kPlain | kLone)) at[e.end] |= kLone;
        }
    }
    return at[end] != 0;
}

// 猜一处手误就能读通，而且没有单个字母的音节（me|e|ting 是凑出来的）
bool reads_repaired(const SyllableGraph & g, uint32_t end) {
    std::vector<char> at(g.out.size() + 1, 0);
    at[g.start] = 1;
    for (uint32_t p = g.start; p < end && p < g.out.size(); p++)
        for (const auto & e : g.out[p]) if (at[p] && !e.syllables.empty() && e.match <= Match::Repair && e.end - p > 1) at[e.end] = 1;
    return at[end];
}

}  // namespace

SyllableGraph Session::graph(const std::string & code, uint32_t from, std::vector<Latin> latin) const {
    const int mode = ext_ ? ext_->latin() : 1;
    if (core_.opt_.latin && mode > 0)
        for (auto & s : core_.opt_.latin(code, from, mode > 1)) latin.push_back(std::move(s));
    const PairCosts costs = core_.habits_.costs();
    SyllableGraph g = core_.spelling_->parse(code, from, costs, latin);
    // 夹着学过的字母，或当作拼音的手误能读通时，不猜英文打错。认出的英文可能只是半截（less|弄），两种都留下比分数
    if (mode < 2 || !core_.opt_.fixed_latin || (ext_ && !ext_->fixes()) || std::any_of(g.latin.begin(), g.latin.end(), [](const Latin & s) { return s.text.empty(); }) ||
        reads_whole(g, static_cast<uint32_t>(code.size())) || reads_repaired(g, static_cast<uint32_t>(code.size()))) return g;
    auto fixed = core_.opt_.fixed_latin(code, from);
    if (fixed.empty()) return g;
    if (!g.latin.empty()) fixed.insert(fixed.end(), latin.begin(), latin.end());
    SyllableGraph h = core_.spelling_->parse(code, from, costs, std::move(fixed));
    return h.latin.empty() ? g : h;
}

Lattice Session::lattice(const std::string & code, uint32_t from) const {
    const Dictionary dict = core_.dictionary();
    const auto build = [&](std::vector<Latin> letters) {
        Lattice l = dict.build(graph(code, from, std::move(letters)), code);
        for (const auto & s : l.graph.latin) {
            if (s.text.empty()) continue;        // 短语里的字母段，已经连着整条短语放进去了
            WordGroup w;
            w.begin = s.begin;
            w.end = s.end;
            w.user.push_back({s.text, s.score});
            w.slip = s.slip;
            w.fixed = s.slip < 0;
            l.out[s.begin].push_back(std::move(w));
        }
        return l;
    };
    if (auto letters = dict.letters(code, from, *core_.spelling_); !letters.empty()) {
        // 整条短语对不上时，这样切会走不到头，用回原来的切法
        Lattice l = build(std::move(letters));
        std::vector<char> seen(l.out.size(), 0);
        seen[l.graph.start] = 1;
        for (uint32_t p = l.graph.start; p < l.graph.reach; p++)
            if (seen[p]) for (const auto & w : l.out[p]) seen[w.end] = 1;
        if (l.lettered && seen[l.graph.reach]) return l;
    }
    return build({});
}

Session::Query Session::run(const std::string & code, uint32_t from, const std::string & context) const {
    Query q;
    const auto & opt = core_.opt_;
    const Dictionary dict = core_.dictionary();
    q.lattice = lattice(code, from);
    const auto & g = q.lattice.graph;
    const auto & first = q.lattice.out[g.start];
    for (const auto & w : first) q.ends.push_back(w.end);
    std::sort(q.ends.begin(), q.ends.end(), std::greater<>());
    q.ends.erase(std::unique(q.ends.begin(), q.ends.end()), q.ends.end());
    // 覆盖全部编码的候选：有一字不差的词时不必造句，否则整句与词按分数比先后
    std::vector<Candidate> words;
    if (!q.ends.empty() && q.ends.front() == g.reach) { words = words_at(q.lattice, g.reach); q.next_end = 1; }
    const bool exact = std::any_of(first.begin(), first.end(), [&](const WordGroup & w) {
        return w.end == g.reach && w.match == Match::Exact;
    });
    size_t lead = words.size();                  // 排在整句前面的词数
    SearchResult found;
    if (!exact) {
        found = search(dict, q.lattice, context, core_.scorer_.get(), opt.search, opt.deadline ? opt.deadline() : std::function<bool()>{});
        if (!found.sentences.empty()) lead = !words.empty() && found.best_word >= found.sentences.front().base;
    }
    q.cands.insert(q.cands.end(), words.begin(), words.begin() + static_cast<std::ptrdiff_t>(lead));
    for (const auto & s : found.sentences) {
        if (std::any_of(words.begin(), words.end(), [&](const Candidate & c) { return c.text == s.text; })) continue;
        Candidate c{s.text, g.reach, {"", s.text}, {}, Candidate::Kind::Sentence, 0, 0, {}};
        c.exact = std::all_of(s.parts.begin(), s.parts.end(), [](const Sentence::Part & p) { return p.group->match == Match::Exact; });
        // 第一句用基础分与词比较；后面几句按总分与它的差往下排，评分器的次序不变
        const auto & top = found.sentences.front();
        c.score = static_cast<float>(top.base - (top.score - s.score));
        for (const auto & part : s.parts) {
            c.parts.push_back({dict.code(*part.group, part.text), part.text});
            c.word.code += (c.word.code.empty() ? "" : " ") + c.parts.back().code;
            c.typed.add(dict.typed(*part.group));
            c.slip += part.group->slip;
            c.repaired = c.repaired || part.group->repaired;
        }
        if (std::any_of(s.parts.begin(), s.parts.end(), [](const Sentence::Part & p) { return p.group->fixed; })) {
            for (const auto & part : s.parts) c.fixed += part.group->fixed ? part.text : code.substr(part.group->begin, part.group->end - part.group->begin);
            for (char & x : c.fixed) if (x >= 'A' && x <= 'Z') x = static_cast<char>(x + 32);
        }
        q.cands.push_back(std::move(c));
    }
    q.cands.insert(q.cands.end(), words.begin() + static_cast<std::ptrdiff_t>(lead), words.end());
    // 要交给模型排时，猜手误得来的不做第一个：模型按第一个的字数取一组来打分，换掉它也要过门槛
    const auto plain = std::find_if(q.cands.begin(), q.cands.end(), [](const Candidate & c) { return !c.repaired; });
    if (ext_ && ext_->scored() && plain != q.cands.end()) {
        std::rotate(q.cands.begin(), plain, plain + 1);
        for (auto & c : q.cands) if (c.repaired) c.score = std::min(c.score, q.cands.front().score);
    }
    for (const auto & m : q.lattice.more) {
        const WordKey k{dict.code(m.group.syllables), m.text};
        const float last = q.cands.empty() ? m.score : q.cands.back().score;
        q.cands.push_back({m.text, g.reach, k, {k}, Candidate::Kind::Completion, std::min(m.score, last), m.group.slip, {}});
    }
    return q;
}

bool Session::expand(Query & q, size_t want) const {
    while (q.cands.size() < want && q.next_end < q.ends.size())
        for (auto & c : words_at(q.lattice, q.ends[q.next_end++])) q.cands.push_back(std::move(c));
    return q.cands.size() >= want;
}

std::vector<Candidate> Session::lookup(const std::string & code, uint32_t from, size_t limit) const {
    Query q = run(code, from, {});
    expand(q, limit);
    if (q.cands.size() > limit) q.cands.resize(limit);
    return std::move(q.cands);
}

std::vector<Candidate> Session::coded_words(const std::string & code) const {
    std::vector<Candidate> out;
    const uint32_t end = static_cast<uint32_t>(code.size());
    const std::string own = code.substr(start());
    using Kind = Candidate::Kind;
    const auto add = [&](std::string text, std::string comment, Kind kind, WordKey word = {}) {
        Candidate c{std::move(text), end, std::move(word), {}, kind, 0, 0, std::move(comment)};
        c.exact = kind != Kind::TableMore;
        out.push_back(std::move(c));
    };
    if (core_.opt_.extras)                       // 自定义短语排在最前。英文、符号与编码相冲，不用
        for (auto & e : core_.opt_.extras(own, {}))
            if (e.place == Extra::Place::Front && e.cand.word.code.empty()) add(std::move(e.cand.text), std::move(e.cand.comment), Kind::Table);
    const auto fresh = [&](const std::string & text, size_t upto) {
        return std::none_of(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(std::min(upto, out.size())), [&](const Candidate & c) { return c.text == text; });
    };
    // 自己的词：正好打完的，以及只差一码的（编码被码表里唯一的词占着时，差一码就能选到）
    struct Own { WordKey key; double weight; int count; bool picked; };
    std::vector<Own> full, near;
    const auto collect = [&](const UserWords & from, bool picked) {
        from.starting(own, [&](const WordKey & k, const UserWords::Record & r, double w) {
            if (r.c > 0 && k.code.size() <= own.size() + 1) (k.code.size() == own.size() ? full : near).push_back({k, w, r.c, picked});
        });
    };
    collect(core_.code_words_, true);
    if (core_.code_make_ && !(core_.mixed_ && reads_pinyin(own))) collect(core_.code_made_, false);   // 混输时不压在拼音前面
    for (auto * v : {&full, &near}) std::stable_sort(v->begin(), v->end(), [](const Own & a, const Own & b) { return a.picked != b.picked ? a.picked : a.weight > b.weight; });
    // 调频：选过两次的提到前面。简码的次序是要背的，不动
    const bool order = core_.code_order_ && own.size() * 2 > core_.table_->rules().max_code;
    if (order) for (const auto & o : full) if (o.picked && o.count > 1) add(o.key.text, {}, core_.table_->has(o.key.code, o.key.text) ? Kind::Table : Kind::UserTable, o.key);
    const size_t front = out.size();
    bool more = false;
    const auto rest_of_own = [&] {               // 码表里正好打完的之后、没打完的之前
        for (const auto & o : full) if (fresh(o.key.text, out.size()) && !core_.table_->has(o.key.code, o.key.text)) add(o.key.text, {}, o.picked ? Kind::UserTable : Kind::Made, o.key);
        more = true;
    };
    for (auto & h : core_.table_->lookup(own)) {
        if (!h.rest.empty() && !more) rest_of_own();
        if (!fresh(h.text, more ? out.size() : front)) continue;
        WordKey key{own + h.rest, h.text};
        const Kind kind = h.rest.empty() ? Kind::Table : Kind::TableMore;
        add(std::move(h.text), std::move(h.rest), kind, std::move(key));
    }
    if (!more) rest_of_own();
    if (core_.table_->rules().completion)
        for (const auto & o : near) if ((o.picked || o.count > 1) && fresh(o.key.text, out.size()) && !core_.table_->has(o.key.code, o.key.text)) add(o.key.text, o.key.code.substr(own.size()), Kind::TableMore, o.key);
    return out;
}

bool Session::reads_pinyin(const std::string & code) const {
    const SyllableGraph g = core_.spelling_->parse(code, 0, core_.habits_.costs());
    const uint32_t end = static_cast<uint32_t>(code.size());
    std::vector<char> at(g.out.size() + 1, 0);
    if (g.reach != end || g.out.empty()) return false;
    at[g.start] = 1;
    for (uint32_t p = g.start; p < end; p++)
        for (const auto & e : g.out[p]) if (at[p] && !e.syllables.empty() && (e.match <= Match::Fuzzy || e.end == end)) at[e.end] = 1;
    return at[end];
}

void Session::place(std::vector<Candidate> & cands, std::vector<Extra> extras) const {
    using Kind = Candidate::Kind;
    // 恰好也是一个英文词的编码，拼成整句的几乎都是凑字（asia → 阿斯啊）；没打完的词则让位给还算通顺的整句（的粉丝）
    constexpr float kFluent = -40.f;
    const auto fluent = [&](const Candidate & c) { return c.kind != Kind::Sentence ? c.exact || c.score > core_.opt_.extra_more_score : c.exact && c.score > kFluent; };
    if (ext_ && !ext_->fixes()) extras.erase(std::remove_if(extras.begin(), extras.end(), [](const Extra & e) { return e.place == Extra::Place::Fixed; }), extras.end());
    size_t full = 0, used = 0, exact = 0, tail = 0, fixed = 0;   // 覆盖全部编码的拼音候选有几个；各类插在第几个之前
    while (full < cands.size() && cands[full].end == upto()) full++;
    while (used < full && cands[used].exact && cands[used].kind == Kind::UserWord) used++;
    for (size_t i = 0; i < full; i++) {
        if (cands[i].kind != Kind::Sentence && (cands[i].exact || cands[i].score > core_.opt_.extra_score)) exact = i + 1;
        if (fluent(cands[i])) tail = i + 1;
        if (cands[i].repaired && cands[i].kind != Kind::Sentence) fixed = i + 1;
    }
    fixed = std::max(fixed, exact);
    constexpr size_t kMoreShown = 3;
    size_t words = std::max(exact, tail);        // 最后一个覆盖全部编码的拼音词之后
    for (size_t i = words; i < full; i++) if (cands[i].kind != Kind::Sentence) words = i + 1;
    constexpr size_t kLateAfter = 8;             // 同音的简拼可能有几百个，不必都排完
    size_t late = std::max(exact, tail);
    for (size_t i = 0, seen = 0; i < full && seen < kLateAfter; i++) if (cands[i].kind != Kind::Sentence && ++seen) late = std::max(late, i + 1);
    const std::vector<Candidate> pinyin = std::exchange(cands, {});
    size_t added = 0;
    const auto put = [&](auto && here) {
        // 分数取在相邻的两个拼音候选之间，按分数排时位置不变。一字不差的比后面勉强拼出的高出一截
        constexpr float kLead = 3.f;
        const size_t next = cands.size() - added;
        const float below = !full ? 0.f : pinyin[std::min(next, full - 1)].score;
        const float above = next && next <= full ? pinyin[next - 1].score : below + kLead;
        for (auto & e : extras) {
            if (e.cand.text.empty() || !here(e)) continue;
            e.cand.end = upto();
            // 用过的英文词，同时有常用的拼音词（bug 与“不过”）：领先多少看用得多不多
            const bool rival = e.cand.kind == Kind::UserTable && !e.cand.word.code.empty() && exact > used;
            const float lead = rival ? std::min(e.cand.score, below + kLead) : below + kLead;
            e.cand.score = e.place == Extra::Place::Tail || e.place == Extra::Place::Late ? below : std::max(below, std::min(above, lead));
            added++;
            cands.push_back(std::move(e.cand));
            e.cand.text.clear();
        }
    };
    std::map<size_t, std::vector<const Extra *>> learned;   // 用过的英文词插在第几个拼音候选之前
    for (auto & e : extras) {                    // 用过的词
        if (e.cand.word.code.empty()) continue;
        std::vector<UserWords::Hit> hits;
        core_.words_.lookup(e.cand.word.code, &hits);
        const auto hit = std::find_if(hits.begin(), hits.end(), [&](const UserWords::Hit & h) { return h.text == e.cand.text; });
        if (hit == hits.end()) continue;
        // 选过原样的写法：它就是一个认识的词，不再当作打错
        if (e.place == Extra::Place::Fixed && e.cand.kind == Kind::TableMore)
            for (auto & x : extras) if (&x != &e && x.place == Extra::Place::Fixed) x.cand.text.clear();
        if (e.place == Extra::Place::Tail) { e.place = Extra::Place::Exact; continue; }
        e.cand.kind = Kind::UserTable;
        // 没用过的英文词相当于 extra_score 分的拼音词，高出来的是个人加分。单看次数时只算一半：
        // 用过一次不等于以后都要英文（bug 与“不过”），多用几次才换；有上文时由重排按全额计
        e.cand.own = std::max(0.f, static_cast<float>(hit->weight) - core_.opt_.extra_score);
        e.cand.score = static_cast<float>(hit->weight) - e.cand.own / 2;
        size_t at = used;
        while (at < exact && pinyin[at].score >= e.cand.score) at++;
        learned[at].push_back(&e);
    }
    put([](const Extra & e) { return e.place == Extra::Place::Front; });
    for (size_t i = 0; i <= pinyin.size(); i++) {
        if (const auto it = learned.find(i); it != learned.end())
            put([&](const Extra & e) { return std::find(it->second.begin(), it->second.end(), &e) != it->second.end(); });
        if (i == exact) put([](const Extra & e) { return e.place == Extra::Place::Exact; });
        if (i == fixed) put([](const Extra & e) { return e.place == Extra::Place::Fixed; });
        // 后面还有拼音词时先放几个，其余的让到它们后面
        size_t more = i == words ? extras.size() : kMoreShown;
        if (i == std::max(exact, tail) || i == words) put([&](const Extra & e) { return e.place != Extra::Place::Late && e.place != Extra::Place::Fixed && more && more--; });
        if (i == late) put([one = 1](const Extra & e) mutable { return e.place == Extra::Place::Late && one-- > 0; });
        if (i < pinyin.size()) cands.push_back(pinyin[i]);
    }
}

// 从起点到 end 的全部词，按分数排好；同样的文字只留分数最高的读音
std::vector<Candidate> Session::words_at(const Lattice & lat, uint32_t end) const {
    const Dictionary dict = core_.dictionary();
    struct Item { double score; const WordGroup * group; const std::string * user; uint32_t word; };
    std::vector<Item> items;
    for (const auto & w : lat.out[lat.graph.start]) {
        if (w.end != end) continue;
        for (const auto & u : w.user) items.push_back({u.weight + w.cost, &w, &u.text, 0});
        for (uint32_t i = 0; i < w.words.count; i++) items.push_back({dict.prior(w.words.begin + i) + w.cost, &w, nullptr, w.words.begin + i});
    }
    const double off = ext_ && ext_->scored() ? 1 - core_.opt_.queue_slip : 0;
    const auto place = [&](const Item & i) { return i.score - off * i.group->slip; };
    constexpr size_t kMost = 1000;               // 简拼能对上几万个词，没有人会翻到这么后面
    if (items.size() > kMost) {
        std::vector<double> scores;
        for (const auto & i : items) scores.push_back(place(i));
        std::nth_element(scores.begin(), scores.begin() + kMost - 1, scores.end(), std::greater<>());
        const double least = scores[kMost - 1];
        items.erase(std::remove_if(items.begin(), items.end(), [&](const Item & i) { return place(i) < least; }), items.end());
    }
    std::stable_sort(items.begin(), items.end(), [&](const Item & a, const Item & b) { return place(a) > place(b); });
    if (items.size() > kMost) items.resize(kMost);
    std::unordered_map<std::string, double> known;      // 用过的词在词库里的分数，词库里没有的按最低词频
    for (const auto & i : items) if (i.user) known.emplace(*i.user, std::log(core_.opt_.score.min_freq) - core_.opt_.score.log_total + i.group->cost);
    if (!known.empty()) {
        for (const auto & i : items) {
            if (i.user) continue;
            const auto it = known.find(dict.lexicon().word_text(i.word));
            if (it != known.end()) it->second = std::max(it->second, i.score);
        }
    }
    std::vector<Candidate> out;
    std::unordered_set<std::string> seen;
    for (const auto & i : items) {
        std::string text = i.user ? *i.user : dict.lexicon().word_text(i.word);
        if (!seen.insert(text).second) continue;
        const WordKey k{dict.code(*i.group, text), text};
        out.push_back({std::move(text), end, k, {k}, i.group->syllables.empty() ? Candidate::Kind::Table : i.user ? Candidate::Kind::UserWord : Candidate::Kind::Word, static_cast<float>(i.score), i.group->slip, {}});
        if (i.user && !i.group->syllables.empty()) out.back().own = static_cast<float>(std::max(0.0, i.score - known.at(*i.user)));
        out.back().exact = i.group->match == Match::Exact;
        out.back().repaired = i.group->repaired;
        out.back().typed = dict.typed(*i.group);
    }
    return out;
}

std::optional<Candidate> Session::resolve(const std::string & text) const {
    const Lattice & lat = q_.lattice;
    if (text.empty() || lat.out.empty() || lat.graph.reach <= lat.graph.start) return std::nullopt;
    const Dictionary dict = core_.dictionary();
    struct Node { double score; uint32_t prev; const WordGroup * group; std::string text; };   // 走到（原码位置，文字长度）的最好走法
    std::map<std::pair<uint32_t, size_t>, Node> best;                                          // 按位置从小到大处理
    const uint32_t from = lat.graph.start;
    best[{from, 0}] = {0, from, nullptr, {}};
    for (auto it = best.begin(); it != best.end(); ++it) {
        const uint32_t p = it->first.first;
        const size_t n = it->first.second;
        const double score = it->second.score;
        if (p >= lat.out.size() || n >= text.size()) continue;
        for (const auto & w : lat.out[p]) {
            auto step = [&](std::string t, double s) {
                if (text.compare(n, t.size(), t) != 0) return;
                s += score + w.cost + dict.options().word_penalty;
                auto [to, fresh] = best.try_emplace({w.end, n + t.size()}, Node{s, p, &w, t});
                if (!fresh && s > to->second.score) to->second = {s, p, &w, std::move(t)};
            };
            for (const auto & u : w.user) step(u.text, u.weight);
            for (uint32_t i = 0; i < w.words.count; i++) {
                const uint32_t id = w.words.begin + i;
                std::string t = dict.lexicon().word_text(id);
                if (t[0] == text[n]) step(std::move(t), dict.prior(id));
            }
        }
    }
    auto at = best.find({lat.graph.reach, text.size()});
    if (at == best.end()) return std::nullopt;
    Candidate c{text, lat.graph.reach, {"", text}, {}, Candidate::Kind::Sentence, static_cast<float>(at->second.score), 0, {}};
    for (; at->second.group; at = best.find({at->second.prev, at->first.second - at->second.text.size()})) {
        c.parts.insert(c.parts.begin(), {dict.code(*at->second.group, at->second.text), at->second.text});
        c.typed.add(dict.typed(*at->second.group));
        c.slip += at->second.group->slip;
    }
    for (const auto & p : c.parts) c.word.code += (c.word.code.empty() ? "" : " ") + p.code;
    if (c.parts.size() == 1) {
        c.kind = Candidate::Kind::Word;
        c.score -= dict.options().word_penalty;  // 与 words_at 同一口径
    }
    return c;
}

// 在拼写图上按读音 want 切分到 end；want 为空时取代价最小的切法
std::vector<uint32_t> Session::split(const std::vector<int> & want, uint32_t end) const {
    const auto & g = q_.lattice.graph;
    if (g.out.empty() || end <= g.start || end > g.reach) return {};
    struct Step { float cost = 0; uint32_t from = 0, mid = 0; bool ok = false; };
    const size_t n = want.empty() ? end - g.start : want.size(), row = end + 1;   // 最多几个音节
    std::vector<Step> best((n + 1) * row);
    best[g.start].ok = true;
    size_t last = 0;
    for (size_t i = 0; i < n; i++) {
        bool any = false;
        for (uint32_t p = g.start; p < end; p++) {
            const Step at = best[i * row + p];
            if (!at.ok) continue;
            for (const auto & e : g.out[p]) {
                if (e.end > end) continue;
                const size_t took = e.next.empty() ? 1 : 2;
                const auto reads = [](const std::vector<uint16_t> & v, int s) { return s < 0 ? v.empty() : std::find(v.begin(), v.end(), s) != v.end(); };
                if (i + took > n || (!want.empty() && !(reads(e.syllables, want[i]) && (took == 1 || reads(e.next, want[i + 1]))))) continue;
                Step & to = best[(i + took) * row + e.end];
                const float cost = at.cost + e.cost - 0.01f;
                if (!to.ok || cost > to.cost) to = {cost, p, e.mid, true};
                any = true;
            }
        }
        if (!any && std::none_of(best.begin() + (i + 1) * row, best.end(), [](const Step & s) { return s.ok; })) break;
        if (best[(i + 1) * row + end].ok && (!last || best[(i + 1) * row + end].cost > best[last * row + end].cost)) last = i + 1;
    }
    std::vector<uint32_t> v;
    for (uint32_t p = end; last;) {
        const Step & at = best[last * row + p];
        v.push_back(p);
        if (at.mid) v.push_back(at.mid);
        last -= at.mid ? 2 : 1;
        p = at.from;
    }
    std::reverse(v.begin(), v.end());
    return v;
}

std::vector<uint32_t> Session::cuts_of(const Candidate & c) const {
    std::vector<int> want;
    const std::string & code = c.word.code;
    for (size_t p = 0; p < code.size();) {
        const size_t e = std::min(code.find(' ', p), code.size());
        want.push_back(core_.lex_->syllable_id(code.substr(p, e - p)));
        p = e + 1;
    }
    return want.empty() ? std::vector<uint32_t>() : split(want, std::min(c.end, q_.lattice.graph.reach));
}

std::vector<uint32_t> Session::cuts() const {
    using Kind = Candidate::Kind;
    if (hl_ < cands_.size()) {
        const Candidate & c = cands_[hl_];
        if (c.kind == Kind::Table || c.kind == Kind::UserTable || c.kind == Kind::TableMore || c.kind == Kind::Made || c.kind == Kind::Symbol) return {c.end};
    }
    if (hl_ < cands_.size())
        if (auto v = cuts_of(cands_[hl_]); !v.empty()) return v;
    return split({}, q_.lattice.graph.reach);
}

}  // namespace suzu::input
