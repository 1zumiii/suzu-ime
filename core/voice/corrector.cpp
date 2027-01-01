#include "voice/corrector.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>
#include <unordered_map>

#include "voice/text.h"

namespace suzu::voice {

namespace {

constexpr int kHypotheses = 16;      // 用前几条识别结果
constexpr int kBeam = 10;            // 词图搜索的束宽
constexpr size_t kPaths = 32;        // 词图里取最好的几条参加挑句
constexpr size_t kBatch = 64;        // 一次最多打分的词数
constexpr int kMaxChars = 96;        // 更长的句子不纠错
constexpr size_t kContextChars = 80;

// 词图搜索的代价：识别分、模型分、每字补偿、近音替换的固定代价、读音距离、识别把握
constexpr double kAsr = 2.1, kLm = .7, kChar = 2.2, kSound = -4.4, kFar = -.85, kUnsure = 1.2;

// 挑句的权重：识别分、模型分、字数、近音替换处数、读音距离、识别把握、是否来自词图、重复字数
enum { ASR, LM, CHARS, SOUND, FAR, UNSURE, LATTICE, REPEATS, FEATURES };
constexpr double kWeights[FEATURES] = {1.9536, 0.6509, 2.3444, -4.0626, -0.9033, 1.1976, -0.5960, 0.7914};
constexpr double kCertain = .01;     // 识别的分歧不超过它的地方不试同音词：几乎不会改到，省下大半时间
constexpr double kGate = .5;         // 期望少错这么多字才改

double log_add(double a, double b) {
    return std::max(a, b) + std::log1p(std::exp(-std::fabs(a - b)));
}

}  // namespace

// 词图的一条边：首选文字的 [from, to) 换成 text
struct Edge {
    int from, to;
    std::u32string text;
    double asr = 0;         // 识别分之差
    bool sound = false;     // 同音、近音替换
    int distance = 0;
    double unsure = 0;
};

struct Candidate {
    std::u32string text, shown;      // shown：去掉重复后给模型看的文字
    double x[FEATURES] = {};
};

struct Corrector::Sentence {
    std::u32string pivot, raw;       // 首选文字（归一化）与它的原文
    std::vector<Unit> units;
    std::vector<double> unsure;      // 每个位置上识别结果的分歧
    std::vector<Edge> edges;
    std::vector<Candidate> candidates;
};

struct Corrector::Path {
    std::u32string text;
    TokenSeq tokens;
    double score = 0;
    std::vector<int> edges;
};

std::unique_ptr<Corrector> Corrector::load(const CorrectorOptions & opt, std::string * err) {
    std::unique_ptr<Corrector> c(new Corrector());
    ModelOptions m;
    m.model_path = opt.model_path;
    m.vocab_path = opt.vocab_path;
    m.n_threads = opt.n_threads;
    m.max_candidates = (int)kBatch;
    m.candidate_max_chars = kMaxChars;
    c->model_ = SuzuModel::load(m, err);
    if (!c->model_ || !c->dict_.load(opt.dictionaries, opt.dictionary_cache, err)) return nullptr;
    return c;
}

TokenSeq Corrector::context_tokens(const std::u32string & previous, size_t room) const {
    std::u32string s = collapse(previous);
    const size_t keep = std::min(kContextChars, room);
    if (s.size() > keep) s.erase(0, s.size() - keep);
    TokenSeq t{kBosToken};
    for (Token x : model_->vocab().encode(encode(s.empty() ? U"，" : U"，" + s + U"，"))) t.push_back(x);
    return t;
}

// 首选文字每个 1～5 字的片段，加上读音相同或相近的词
void Corrector::add_sound_alikes(Sentence & s) const {
    static constexpr size_t kTop[] = {8, 12, 8, 4, 3};
    const int n = (int)s.pivot.size();
    const std::vector<Syllable> sound = dict_.read(s.pivot);
    std::vector<std::pair<std::vector<Syllable>, int>> keys;   // 读音与它和原读音的距离
    std::unordered_map<uint64_t, size_t> seen;
    auto offer = [&](const std::vector<Syllable> & k, int d) {
        auto [it, fresh] = seen.emplace(PinyinDict::key(k.data(), (int)k.size()), keys.size());
        if (fresh) keys.push_back({k, d});
        else keys[it->second].second = std::min(keys[it->second].second, d);
    };
    for (int i = 0; i < n; i++) {
        for (int len = 1; len <= PinyinDict::kMaxSpan; len++) {
            const int j = i + len;
            if (j > n || s.units[j - 1].frozen || sound[j - 1] == kNoSyllable) break;
            if (*std::max_element(s.unsure.begin() + i, s.unsure.begin() + j) <= kCertain) continue;
            const int limit = len > 1 ? 4 : 1;
            keys.clear();
            seen.clear();
            const std::vector<Syllable> own(sound.begin() + i, sound.begin() + j);
            offer(own, 0);
            for (int z = 0; z < len; z++) {   // 多音字
                const auto [r0, r1] = dict_.char_readings(s.pivot[i + z]);
                for (auto r = r0; r != r1; ++r) {
                    auto k = own;
                    k[z] = *r;
                    offer(k, 0);
                }
            }
            const size_t exact = keys.size();
            for (size_t q = 0; q < exact; q++) {
                auto k = keys[q].first;
                for (int z = 0; z < len; z++) {
                    const Syllable old = k[z];
                    for (const auto & a : dict_.near(old)) {
                        if (a.distance > limit) break;
                        k[z] = a.syllable;
                        offer(k, a.distance);
                        if (a.distance != 1 || len >= 4) continue;
                        for (int y = z + 1; y < len; y++) {
                            const Syllable second = k[y];
                            for (const auto & b : dict_.near(second)) {
                                if (a.distance + b.distance > limit) break;
                                k[y] = b.syllable;
                                offer(k, a.distance + b.distance);
                            }
                            k[y] = second;
                        }
                    }
                    k[z] = old;
                }
            }
            struct Found {
                uint32_t word;
                double score;
                int distance;
            };
            std::vector<Found> found;
            std::unordered_map<uint32_t, size_t> at;
            for (const auto & [k, d] : keys) {
                const auto [w0, w1] = dict_.words(PinyinDict::key(k.data(), len));
                for (auto w = w0; w != w1; ++w) {
                    const double v = std::log((double)w->freq + 1) - d;
                    auto [it, fresh] = at.emplace(w->word, found.size());
                    if (fresh) found.push_back({w->word, v, d});
                    else if (found[it->second].score < v) found[it->second] = {w->word, v, d};
                }
            }
            std::stable_sort(found.begin(), found.end(), [](auto & a, auto & b) { return a.score > b.score; });
            double unsure = 0;
            for (int z = i; z < j; z++) unsure += std::log(s.unsure[z] + .03) / len;
            const std::u32string here = s.pivot.substr(i, len);
            size_t taken = 0;
            for (const Found & f : found) {
                if (taken == kTop[len - 1]) break;
                Edge e{i, j, dict_.word(f.word), 0, true, f.distance, unsure};
                if (e.text == here) continue;
                taken++;
                const bool known = std::any_of(s.edges.begin(), s.edges.end(), [&](const Edge & o) {
                    return o.from == e.from && o.to == e.to && o.text == e.text;
                });
                if (!known) s.edges.push_back(std::move(e));
            }
        }
    }
}

// 在词图上做束搜索，最好的几条加进候选
bool Corrector::search(const TokenSeq & context, Sentence & s) {
    const int n = (int)s.pivot.size();
    std::vector<TokenSeq> tokens;
    std::vector<double> cost;
    for (const Edge & e : s.edges) {
        tokens.push_back(model_->vocab().encode(encode(e.text)));
        cost.push_back(e.sound ? kSound + kFar * e.distance + kUnsure * e.unsure : kAsr * e.asr);
    }
    // 按分数取前几条，文字相同的只留最好的
    auto prune = [](std::vector<Path> & v, size_t keep) {
        std::stable_sort(v.begin(), v.end(), [](const Path & a, const Path & b) { return a.score > b.score; });
        std::set<std::u32string> seen;
        std::vector<Path> o;
        for (Path & p : v) {
            if (o.size() == keep) break;
            if (seen.insert(p.text).second) o.push_back(std::move(p));
        }
        v.swap(o);
    };
    std::vector<std::vector<Path>> at(n + 1);
    at[0].emplace_back();
    at[0][0].tokens = context;
    DecodeStats stats;
    for (int v = 0; v < n; v++) {
        auto & here = at[v];
        prune(here, kBeam);
        if (here.empty()) continue;
        std::vector<int> out;
        std::vector<std::vector<TokenSeq>> words;
        size_t count = 0;
        for (size_t i = 0; i < s.edges.size(); i++) {
            if (s.edges[i].from != v) continue;
            out.push_back((int)i);
            if (tokens[i].empty()) continue;
            if (count++ % kBatch == 0) words.emplace_back();
            words.back().push_back(tokens[i]);
        }
        std::vector<ScoreGroup> groups;
        for (const Path & p : here) for (const auto & w : words) groups.push_back({&p.tokens, &w});
        std::vector<std::vector<double>> lm;
        if (!groups.empty() && !model_->score_groups(groups, &lm, &stats)) return false;
        for (size_t i = 0; i < here.size(); i++) {
            size_t z = 0;
            for (int id : out) {
                const Edge & e = s.edges[id];
                double d = 0;
                if (!tokens[id].empty()) d = lm[i * words.size() + z / kBatch][z % kBatch], z++;
                Path p = here[i];
                p.text += e.text;
                p.score += cost[id] + kLm * d + kChar * (double)tokens[id].size();
                p.tokens.insert(p.tokens.end(), tokens[id].begin(), tokens[id].end());
                p.edges.push_back(id);
                at[e.to].push_back(std::move(p));
            }
        }
        std::vector<Path>().swap(here);
    }
    prune(at[n], kPaths);
    std::set<std::u32string> seen;
    for (const Candidate & c : s.candidates) seen.insert(c.text);
    for (const Path & p : at[n]) {
        if (!seen.insert(p.text).second) continue;
        Candidate c;
        c.text = p.text;
        c.x[LATTICE] = 1;
        for (int id : p.edges) {
            const Edge & e = s.edges[id];
            c.x[ASR] += e.asr;
            if (e.sound) c.x[SOUND] += 1, c.x[FAR] += e.distance, c.x[UNSURE] += e.unsure;
        }
        s.candidates.push_back(std::move(c));
    }
    return true;
}

// 给候选打整句分，填好各项特征
bool Corrector::score(const TokenSeq & context, Sentence & s) {
    std::vector<TokenSeq> batch;
    std::vector<double> lm, part;
    DecodeStats stats;
    for (size_t i = 0; i < s.candidates.size(); i++) {
        Candidate & c = s.candidates[i];
        c.shown = collapse(c.text);
        batch.push_back(model_->vocab().encode(encode(c.shown + U"，")));
        if (batch.size() < kBatch && i + 1 < s.candidates.size()) continue;
        if (!model_->score(context, batch, &part, &stats)) return false;
        lm.insert(lm.end(), part.begin(), part.end());
        batch.clear();
    }
    for (size_t i = 0; i < s.candidates.size(); i++) {
        Candidate & c = s.candidates[i];
        c.x[LM] = lm[i];
        c.x[CHARS] = (double)c.shown.size();
        c.x[REPEATS] = (double)c.text.size() - (double)c.shown.size();
    }
    return true;
}

std::string Corrector::correct(const Hypotheses & hypotheses, const std::u32string & previous, std::u32string * heard) {
    if (heard) heard->clear();
    if (hypotheses.empty()) return {};
    // 只差标点、语气词的合成一条，概率相加
    struct Heard {
        std::u32string text, raw;
        double score;
        std::vector<Op> ops;
    };
    std::vector<Heard> pool;
    for (size_t i = 0; i < hypotheses.size() && i < kHypotheses; i++) {
        const std::u32string raw = decode(hypotheses[i].first), t = normalize(raw);
        auto it = std::find_if(pool.begin(), pool.end(), [&](const Heard & h) { return h.text == t; });
        if (it == pool.end()) pool.push_back({t, raw, hypotheses[i].second, {}});
        else it->score = log_add(it->score, hypotheses[i].second);
    }
    std::stable_sort(pool.begin(), pool.end(), [](const Heard & a, const Heard & b) { return a.score > b.score; });

    const std::string & top = hypotheses[0].first;
    Sentence s;
    s.pivot = pool[0].text;
    s.raw = pool[0].raw;
    s.units = split_units(s.raw);
    if (heard) *heard = s.pivot;
    const int n = (int)s.pivot.size();
    if (n == 0 || n > kMaxChars) return top;

    auto substitution = [&](char32_t a, char32_t b) { return .7 + .08 * std::min(dict_.char_distance(a, b), 6); };
    const double best = pool[0].score;
    double total = 0;
    for (Heard & h : pool) {
        h.ops = align(s.pivot, h.text, substitution);
        h.score -= best;
        total += std::exp(h.score);
    }
    s.unsure.assign(n + 1, 0);
    for (const Heard & h : pool) {
        for (const Op & op : h.ops) {
            for (int z = op.from; z < std::max(op.to, op.from + 1); z++) s.unsure[z] += std::exp(h.score) / total;
        }
    }
    for (double & u : s.unsure) u = std::min(u, 1.0);

    // 动到数字、英文的候选不要
    auto allowed = [&](const std::vector<Op> & ops) {
        return std::all_of(ops.begin(), ops.end(), [&](const Op & op) {
            for (int z = op.from; z < op.to; z++) if (s.units[z].frozen) return false;
            return std::all_of(op.text.begin(), op.text.end(), is_han);
        });
    };
    pool.erase(std::remove_if(pool.begin(), pool.end(), [&](const Heard & h) { return !allowed(h.ops); }), pool.end());
    for (const Heard & h : pool) {
        Candidate c;
        c.text = h.text;
        c.x[ASR] = h.score;
        s.candidates.push_back(std::move(c));
    }

    // 各处改动的识别分之差：假定可加，从改动少的候选推起
    std::vector<const Heard *> order;
    for (const Heard & h : pool) order.push_back(&h);
    std::stable_sort(order.begin(), order.end(), [](auto a, auto b) {
        return a->ops.size() != b->ops.size() ? a->ops.size() < b->ops.size() : a->score > b->score;
    });
    std::vector<std::pair<Op, double>> changes;
    for (const Heard * h : order) {
        double rest = h->score;
        std::vector<const Op *> fresh;
        for (const Op & op : h->ops) {
            auto it = std::find_if(changes.begin(), changes.end(), [&](auto & c) { return c.first == op; });
            if (it != changes.end()) rest -= it->second; else fresh.push_back(&op);
        }
        for (const Op * op : fresh) changes.push_back({*op, std::min(-.05, rest / (double)fresh.size())});
    }

    for (int i = 0; i < n; i++) s.edges.push_back({i, i + 1, s.pivot.substr(i, 1)});
    const std::u32string core = collapse(s.pivot);
    for (const auto & [op, delta] : changes) {
        // 只增删重复字的不进词图，免得占满束宽
        if (collapse(s.pivot.substr(0, op.from) + op.text + s.pivot.substr(op.to)) == core) continue;
        Edge e{op.from, op.to, op.text, delta};
        if (op.from == op.to) {   // 插入的字并到相邻的字上
            if (op.from < n) e.to++, e.text += s.pivot[op.from];
            else e.from--, e.text = s.pivot[n - 1] + e.text;
        }
        auto it = std::find_if(s.edges.begin(), s.edges.end(), [&](const Edge & o) {
            return o.from == e.from && o.to == e.to && o.text == e.text;
        });
        if (it == s.edges.end()) s.edges.push_back(std::move(e));
        else if (it->asr < delta) it->asr = delta;
    }
    add_sound_alikes(s);

    const int room = model_->n_ctx_train() - n - 16;
    if (room < 0) return top;
    const TokenSeq context = context_tokens(previous, (size_t)room);
    if (!search(context, s) || !score(context, s)) return top;

    // 最小期望字错：候选按得分折成概率，挑与其他候选平均差得最少的一条
    std::vector<double> p;
    for (const Candidate & c : s.candidates) p.push_back(std::inner_product(c.x, c.x + FEATURES, kWeights, 0.0));
    const double peak = *std::max_element(p.begin(), p.end());
    double sum = 0;
    for (double & v : p) sum += v = std::exp(v - peak);
    std::vector<size_t> likely;
    for (size_t i = 0; i < p.size(); i++) if ((p[i] /= sum) > 1e-3 || i == 0) likely.push_back(i);
    size_t pick = 0;
    double least = 0, keep = 0;
    for (size_t k = 0; k < likely.size(); k++) {
        double risk = 0;
        for (size_t j : likely) risk += p[j] * distance(s.candidates[likely[k]].text, s.candidates[j].text);
        if (k == 0) keep = least = risk;
        else if (risk < least) least = risk, pick = likely[k];
    }
    const std::u32string & text = s.candidates[keep - least > kGate ? pick : 0].text;

    // 落实到识别首选的原文上
    const std::u32string shown = decode(top), plain = normalize(shown);
    if (plain == text) return top;
    const auto units = split_units(shown);
    const auto ops = align(plain, text, substitution);
    const bool frozen = std::any_of(ops.begin(), ops.end(), [&](const Op & op) {
        return std::any_of(units.begin() + op.from, units.begin() + op.to, [](const Unit & u) { return u.frozen; });
    });
    const std::u32string fixed = frozen ? patch(s.raw, s.units, align(s.pivot, text, substitution)) : patch(shown, units, ops);
    return normalize(fixed) == text ? encode(fixed) : top;
}

}  // namespace suzu::voice
