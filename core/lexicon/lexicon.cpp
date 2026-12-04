#include "lexicon/lexicon.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <unordered_set>

namespace suzu {

namespace {

std::vector<std::string> split(const std::string & s, char sep) {
    std::vector<std::string> out;
    size_t b = 0;
    for (size_t i = 0; i <= s.size(); i++) {
        if (i == s.size() || s[i] == sep) {
            if (i > b) out.push_back(s.substr(b, i - b));
            b = i + 1;
        }
    }
    return out;
}

bool is_two_letter_initial(const std::string & s, size_t pos) {
    return pos + 1 < s.size() && s[pos + 1] == 'h' && (s[pos] == 'z' || s[pos] == 'c' || s[pos] == 's');
}

void compact_lattice_words(std::vector<LatticeWord> * vec, size_t keep_max) {
    std::stable_sort(vec->begin(), vec->end(),
                     [](const LatticeWord & a, const LatticeWord & b) { return a.weight > b.weight; });
    std::unordered_set<std::string> seen;
    std::vector<LatticeWord> out;
    out.reserve(std::min(vec->size(), keep_max));
    for (auto & w : *vec) {
        if (!seen.insert(w.text).second) continue;
        out.push_back(std::move(w));
        if (out.size() >= keep_max) break;
    }
    out.shrink_to_fit();
    vec->swap(out);
}

}  // namespace

void Lexicon::append_syl_id(std::string * key, uint16_t id) {
    key->push_back(static_cast<char>(id & 0xFFu));
    key->push_back(static_cast<char>((id >> 8) & 0xFFu));
}

bool Lexicon::load(const std::vector<std::string> & dict_files, const Vocab & vocab, int min_chars, int max_chars,
                   std::string * err) {
    min_chars_ = std::max(1, min_chars);
    max_chars_ = std::min(3, std::max(min_chars_, max_chars));
    entries_.clear();
    freq_.clear();
    syllables_.clear();
    syllable_id_.clear();
    buckets_.clear();
    lattice_exact_.clear();
    lattice_initial_.clear();
    initial_ok_.assign(26, 0);
    max_syllable_len_ = 0;
    int files_read = 0;
    for (const auto & path : dict_files) {
        std::ifstream in(path, std::ios::binary);
        if (!in) continue;
        files_read++;
        std::string line;
        bool body = false;   // 词条在 YAML 头（以 ... 结束）之后
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!body) {
                if (line.rfind("...", 0) == 0) body = true;
                continue;
            }
            if (line.empty() || line[0] == '#') continue;
            auto f = split(line, '\t');
            if (f.size() < 2) continue;
            TokenSeq toks = vocab.encode(f[0]);
            if (toks.empty() || (int)toks.size() > kLatticeMaxChars) continue;
            bool oov = false;
            for (Token t : toks) if (t == kUnkToken || t <= kBosToken || t > 0xFFFF) oov = true;
            if (oov) continue;
            auto syl = split(f[1], ' ');
            if (syl.size() != toks.size()) continue;
            const int32_t weight = f.size() >= 3 ? atoi(f[2].c_str()) : 0;
            std::string syl_key;
            syl_key.reserve(toks.size() * 2);
            uint16_t syl_ids[kLatticeMaxChars];
            std::string bucket_key;
            bool bad = false;
            for (size_t i = 0; i < toks.size(); i++) {
                const std::string & s = syl[i];
                if (s.empty() || s[0] < 'a' || s[0] > 'z') { bad = true; break; }
                auto it = syllable_id_.find(s);
                uint16_t id;
                if (it == syllable_id_.end()) {
                    id = (uint16_t)syllables_.size();
                    syllables_.push_back(s);
                    syllable_id_.emplace(s, id);
                    max_syllable_len_ = std::max(max_syllable_len_, s.size());
                    initial_ok_[(size_t)(s[0] - 'a')] = 1;
                } else {
                    id = it->second;
                }
                syl_ids[i] = id;
                append_syl_id(&syl_key, id);
                bucket_key.push_back(s[0]);
            }
            if (bad) continue;
            if ((int)toks.size() >= min_chars_ && (int)toks.size() <= max_chars_) {
                Entry e{};
                e.n = (uint8_t)toks.size();
                e.weight = weight;
                for (size_t i = 0; i < toks.size(); i++) {
                    e.tok[i] = (uint16_t)toks[i];
                    e.syl[i] = syl_ids[i];
                }
                buckets_[bucket_key].push_back((uint32_t)entries_.size());
                entries_.push_back(e);
            }
            LatticeWord lw{f[0], toks, weight};
            if (toks.size() == 1) {
                const std::string & s0 = syl[0];
                lattice_initial_[std::string(1, s0[0])].push_back(lw);
                if (is_two_letter_initial(s0, 0)) lattice_initial_[s0.substr(0, 2)].push_back(lw);
            }
            lattice_exact_[syl_key].push_back(std::move(lw));
        }
    }
    if (files_read == 0 || entries_.empty()) {
        if (err) *err = "lexicon: no usable dictionary (" + std::to_string(files_read) + " files read)";
        entries_.clear();
        lattice_exact_.clear();
        lattice_initial_.clear();
        return false;
    }
    for (auto & kv : buckets_) {
        std::stable_sort(kv.second.begin(), kv.second.end(),
                         [this](uint32_t a, uint32_t b) { return entries_[a].weight > entries_[b].weight; });
        kv.second.shrink_to_fit();
    }
    for (auto & kv : lattice_exact_) compact_lattice_words(&kv.second, kLatticeKeepMax);
    for (auto & kv : lattice_initial_) compact_lattice_words(&kv.second, kLatticeKeepMax);
    freq_.reserve(entries_.size());
    for (const Entry & e : entries_) freq_.push_back({hash_tokens(e.tok, e.n), e.weight});
    std::sort(freq_.begin(), freq_.end(), [](const FreqEntry & a, const FreqEntry & b) {
        return a.key != b.key ? a.key < b.key : a.weight > b.weight;
    });
    freq_.erase(std::unique(freq_.begin(), freq_.end(),
                            [](const FreqEntry & a, const FreqEntry & b) { return a.key == b.key; }),
                freq_.end());
    freq_.shrink_to_fit();
    entries_.shrink_to_fit();   // 逐条追加时数组按倍数扩容，收缩到实际大小（手机上内存紧）
    return true;
}

uint64_t Lexicon::hash_tokens(const uint16_t * t, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) {
        h = (h ^ t[i]) * 1099511628211ull;
        h = (h ^ 0x9e) * 1099511628211ull;
    }
    return h;
}

int Lexicon::word_weight(const TokenSeq & toks) const {
    if ((int)toks.size() < min_chars_ || (int)toks.size() > max_chars_) return -1;
    uint16_t t[3];
    for (size_t i = 0; i < toks.size(); i++) {
        if (toks[i] > 0xFFFF) return -1;
        t[i] = (uint16_t)toks[i];
    }
    uint64_t k = hash_tokens(t, toks.size());
    auto it = std::lower_bound(freq_.begin(), freq_.end(), k,
                               [](const FreqEntry & a, uint64_t key) { return a.key < key; });
    return (it != freq_.end() && it->key == k) ? it->weight : -1;
}

TokenSeq Lexicon::tokens(uint32_t e) const {
    const Entry & x = entries_[e];
    return TokenSeq(x.tok, x.tok + x.n);
}

bool Lexicon::unit_matches(const InputUnit & u, uint16_t syl) const {
    const std::string & s = syllables_[syl];
    if (!u.initial) return s == u.text;
    return s.compare(0, u.text.size(), u.text) == 0;
}

bool Lexicon::can_split_full(const std::string & s) const {
    // 动态规划：ok[i] 表示前 i 个字母能切成纯音节
    std::vector<char> ok(s.size() + 1, 0);
    ok[0] = 1;
    for (size_t i = 0; i < s.size(); i++) {
        if (!ok[i]) continue;
        for (size_t len = 1; len <= max_syllable_len_ && i + len <= s.size(); len++)
            if (syllable_id_.count(s.substr(i, len))) ok[i + len] = 1;
    }
    return ok[s.size()] != 0;
}

void Lexicon::segment_from(const std::string & s, size_t pos, Segmentation & cur, std::vector<Segmentation> * out,
                           int max_segs) const {
    if ((int)out->size() >= max_segs) return;
    if (pos == s.size()) {
        if (!cur.empty()) out->push_back(cur);
        return;
    }
    if ((int)cur.size() >= max_chars_) return;
    // 完整音节（长的先试）
    for (size_t len = std::min(max_syllable_len_, s.size() - pos); len >= 1; len--) {
        std::string sub = s.substr(pos, len);
        if (!syllable_id_.count(sub)) continue;
        cur.push_back({sub, false});
        segment_from(s, pos + len, cur, out, max_segs);
        cur.pop_back();
    }
    // 声母：zh、ch、sh，或单个首字母。单个字母本身也是音节时（如 a、e），作为声母时匹配以它开头的音节
    if (is_two_letter_initial(s, pos)) {
        cur.push_back({s.substr(pos, 2), true});
        segment_from(s, pos + 2, cur, out, max_segs);
        cur.pop_back();
    }
    char c = s[pos];
    if (c >= 'a' && c <= 'z' && initial_ok_[(size_t)(c - 'a')]) {
        cur.push_back({std::string(1, c), true});
        segment_from(s, pos + 1, cur, out, max_segs);
        cur.pop_back();
    }
}

std::vector<Segmentation> Lexicon::segment(const std::string & input, bool * full_pinyin, int max_segs) const {
    // 只认小写字母与隔音符（'）；隔音符处必须断开
    std::vector<Segmentation> out;
    if (full_pinyin) *full_pinyin = false;
    if (input.empty() || entries_.empty()) return out;
    for (char c : input)
        if (!((c >= 'a' && c <= 'z') || c == '\'')) return out;
    auto parts = split(input, '\'');
    if (parts.empty()) return out;
    if (full_pinyin) {
        bool all = true;
        for (auto & p : parts) if (!can_split_full(p)) { all = false; break; }
        *full_pinyin = all;
    }
    // 各段分别切分，再按段组合（单元总数受 max_chars 限制）
    std::vector<Segmentation> acc = {Segmentation{}};
    for (auto & p : parts) {
        // 一段内的单元数不超过 max_chars；最少单元数在各段组合之后再检查
        std::vector<Segmentation> mine;
        Segmentation cur;
        segment_from(p, 0, cur, &mine, max_segs);
        std::vector<Segmentation> next;
        for (auto & a : acc)
            for (auto & m : mine) {
                if ((int)(a.size() + m.size()) > max_chars_) continue;
                Segmentation x = a;
                x.insert(x.end(), m.begin(), m.end());
                next.push_back(std::move(x));
                if ((int)next.size() >= max_segs) break;
            }
        acc.swap(next);
        if (acc.empty()) return out;
    }
    for (auto & a : acc)
        if ((int)a.size() >= min_chars_) out.push_back(std::move(a));
    return out;
}

std::vector<uint32_t> Lexicon::match(const std::vector<Segmentation> & segs) const {
    std::vector<uint32_t> hits;
    for (const auto & seg : segs) {
        std::string key;
        for (const auto & u : seg) key.push_back(u.text[0]);
        auto it = buckets_.find(key);
        if (it == buckets_.end()) continue;
        for (uint32_t e : it->second) {
            const Entry & x = entries_[e];
            bool ok = true;
            for (size_t i = 0; i < seg.size() && ok; i++) ok = unit_matches(seg[i], x.syl[i]);
            if (ok) hits.push_back(e);
        }
    }
    // 按词频降序；同一个词（字的编号相同）只留词频最高的一条
    std::stable_sort(hits.begin(), hits.end(), [this](uint32_t a, uint32_t b) {
        return entries_[a].weight > entries_[b].weight;
    });
    std::vector<uint32_t> out;
    std::unordered_set<uint64_t> seen;
    for (uint32_t e : hits) {
        const Entry & x = entries_[e];
        uint64_t k = x.n;
        for (int i = 0; i < x.n; i++) k = k * 65536 + x.tok[i];
        if (seen.insert(k).second) out.push_back(e);
    }
    return out;
}

Lattice Lexicon::build_lattice(const std::string & input, int max_homophones) const {
    if (input.empty() || lattice_exact_.empty() || max_homophones <= 0) return {};
    const size_t keep = std::min<size_t>((size_t)max_homophones, kLatticeKeepMax);

    std::string clean;
    clean.reserve(input.size());
    std::vector<char> forced_break(input.size() + 1, 0);
    for (char c : input) {
        if (c >= 'a' && c <= 'z') {
            clean.push_back(c);
        } else if (c == '\'') {
            if (!clean.empty()) forced_break[clean.size()] = 1;
        } else {
            return {};
        }
    }
    const size_t N = clean.size();
    if (N == 0) return {};

    auto crosses_break = [&](size_t u, size_t v) {
        for (size_t k = u + 1; k < v; k++) {
            if (forced_break[k]) return true;
        }
        return false;
    };

    struct SylEdge {
        size_t end = 0;
        uint16_t id = 0;
    };
    struct InitEdge {
        size_t end = 0;
        std::string init;
    };

    // 判断 sub 是否为某个合法音节的前缀（含自身）
    auto is_syl_prefix = [&](const std::string & sub) -> bool {
        if (sub.empty()) return false;
        for (const auto & s : syllables_) {
            if (s.size() >= sub.size() && s.compare(0, sub.size(), sub) == 0) return true;
        }
        return false;
    };

    std::vector<std::vector<SylEdge>> full_edges(N);
    for (size_t u = 0; u < N; u++) {
        const size_t lim = std::min(max_syllable_len_, N - u);
        for (size_t len = 1; len <= lim; len++) {
            if (crosses_break(u, u + len)) break;
            auto it = syllable_id_.find(clean.substr(u, len));
            if (it != syllable_id_.end()) full_edges[u].push_back({u + len, it->second});
        }
    }

    auto compute_reach = [&](const std::vector<std::vector<InitEdge>> * init_edges,
                             std::vector<char> * fwd, std::vector<char> * bwd) {
        fwd->assign(N + 1, 0);
        bwd->assign(N + 1, 0);
        (*fwd)[0] = 1;
        for (size_t u = 0; u < N; u++) {
            if (!(*fwd)[u]) continue;
            for (const auto & e : full_edges[u]) (*fwd)[e.end] = 1;
            if (init_edges) {
                for (const auto & e : (*init_edges)[u]) (*fwd)[e.end] = 1;
            }
        }
        (*bwd)[N] = 1;
        for (size_t u = N; u-- > 0;) {
            for (const auto & e : full_edges[u]) {
                if ((*bwd)[e.end]) { (*bwd)[u] = 1; break; }
            }
            if (!(*bwd)[u] && init_edges) {
                for (const auto & e : (*init_edges)[u]) {
                    if ((*bwd)[e.end]) { (*bwd)[u] = 1; break; }
                }
            }
        }
    };

    std::vector<char> fwd, bwd;
    compute_reach(nullptr, &fwd, &bwd);
    std::vector<std::vector<InitEdge>> init_edges;
    bool use_init = false;
    if (!fwd[N]) {
        // 无法纯全拼到达终点（例如简拼或末尾未完音节）：补充声母边与末尾音节前缀边
        use_init = true;
        init_edges.resize(N);
        for (size_t u = 0; u < N; u++) {
            if (is_two_letter_initial(clean, u) && !crosses_break(u, u + 2)) {
                std::string s = clean.substr(u, 2);
                if (lattice_initial_.count(s)) init_edges[u].push_back({u + 2, std::move(s)});
            }
            char c = clean[u];
            if (c >= 'a' && c <= 'z' && initial_ok_[(size_t)(c - 'a')]) {
                std::string s(1, c);
                if (lattice_initial_.count(s)) init_edges[u].push_back({u + 1, std::move(s)});
            }
            // 末尾未完音节（如 chuan -> chuang, tansu -> tansuo 的尾部前缀）
            if (N - u >= 2 && N - u <= max_syllable_len_ && !crosses_break(u, N)) {
                std::string tail = clean.substr(u, N - u);
                if (!syllable_id_.count(tail) && is_syl_prefix(tail)) {
                    bool dup = false;
                    for (const auto & ie : init_edges[u]) if (ie.end == N) { dup = true; break; }
                    if (!dup) init_edges[u].push_back({N, std::move(tail)});
                }
            }
        }
        compute_reach(&init_edges, &fwd, &bwd);
        if (!fwd[N]) return {};
    }

    // 复用 entries_ / buckets_ 按词频降序快速查 2–3 字含简拼或末尾前缀的词（最多取 keep 条即停）
    struct MixStep {
        size_t end = 0;
        std::string text;
        bool prefix = false;   // true 表示前缀匹配（声母或末尾未完音节），false 表示精确音节匹配
    };
    auto match_bucket_words = [&](const std::vector<MixStep> & steps, std::vector<LatticeWord> * dst) {
        if ((int)steps.size() < min_chars_ || (int)steps.size() > max_chars_) return;
        std::string bkey;
        bkey.reserve(steps.size());
        for (const auto & st : steps) bkey.push_back(st.text[0]);
        auto it = buckets_.find(bkey);
        if (it == buckets_.end()) return;
        size_t found = 0;
        std::unordered_set<uint64_t> seen_tok;
        for (uint32_t e : it->second) {
            const Entry & x = entries_[e];
            if (x.n != steps.size()) continue;
            bool ok = true;
            for (size_t i = 0; i < steps.size(); i++) {
                const std::string & s = syllables_[x.syl[i]];
                if (steps[i].prefix) {
                    if (s.size() < steps[i].text.size() || s.compare(0, steps[i].text.size(), steps[i].text) != 0) {
                        ok = false; break;
                    }
                } else {
                    if (s != steps[i].text) { ok = false; break; }
                }
            }
            if (!ok) continue;
            uint64_t tk = hash_tokens(x.tok, x.n);
            if (!seen_tok.insert(tk).second) continue;
            // 从 lattice_exact_ 取回对应 UTF-8 文本（确保文本精确）
            std::string skey;
            skey.reserve(x.n * 2);
            for (int i = 0; i < x.n; i++) append_syl_id(&skey, x.syl[i]);
            auto lit = lattice_exact_.find(skey);
            if (lit != lattice_exact_.end()) {
                for (const auto & lw : lit->second) {
                    if (lw.tokens.size() == x.n) {
                        bool same = true;
                        for (int i = 0; i < x.n; i++) if (lw.tokens[i] != x.tok[i]) { same = false; break; }
                        if (same) {
                            dst->push_back(lw);
                            found++;
                            break;
                        }
                    }
                }
            }
            if (found >= keep) break;
        }
    };

    Lattice lattice(N + 1);
    for (size_t u = 0; u < N; u++) {
        if (!fwd[u] || !bwd[u]) continue;
        std::map<size_t, std::vector<LatticeWord>> spans;
        std::string key;
        key.reserve(kLatticeMaxChars * 2);
        int visits = 0;

        auto dfs = [&](auto && self, size_t cur, int depth) -> void {
            if (cur >= N || depth >= kLatticeMaxChars || visits >= 256) return;
            for (const auto & e : full_edges[cur]) {
                if (!bwd[e.end]) continue;
                visits++;
                if (visits > 256) return;
                const size_t old_sz = key.size();
                append_syl_id(&key, e.id);
                auto it = lattice_exact_.find(key);
                if (it != lattice_exact_.end()) {
                    auto & dst = spans[e.end];
                    const size_t take = std::min(keep, it->second.size());
                    dst.insert(dst.end(), it->second.begin(), it->second.begin() + take);
                }
                self(self, e.end, depth + 1);
                key.resize(old_sz);
            }
        };
        dfs(dfs, u, 0);

        // 2–3 字含简拼或末尾音节前缀的词图边（如 jian+ch=坚持、tan+su=探索、c+x=查询）
        std::vector<MixStep> msteps;
        int mvisits = 0;
        auto mdfs = [&](auto && self, size_t cur, bool has_prefix) -> void {
            if (cur >= N || (int)msteps.size() >= max_chars_ || mvisits >= 128) return;
            for (const auto & e : full_edges[cur]) {
                if (!bwd[e.end]) continue;
                mvisits++;
                if (mvisits > 128) return;
                // 到达终点的完整音节也可能只是更长音节的前缀（如 su->suo, chuan->chuang）
                const bool tail_pre = (e.end == N);
                msteps.push_back({e.end, syllables_[e.id], tail_pre});
                if ((has_prefix || tail_pre) && (int)msteps.size() >= min_chars_) {
                    match_bucket_words(msteps, &spans[e.end]);
                }
                self(self, e.end, has_prefix || tail_pre);
                msteps.pop_back();
            }
            if (use_init) {
                bool has_valid_full = false;
                for (const auto & fe : full_edges[cur]) {
                    if (bwd[fe.end] && fe.end - cur >= 2) { has_valid_full = true; break; }
                }
                if (!has_valid_full) {
                    for (const auto & ie : init_edges[cur]) {
                        if (!bwd[ie.end]) continue;
                        mvisits++;
                        if (mvisits > 128) return;
                        msteps.push_back({ie.end, ie.init, true});
                        if ((int)msteps.size() >= min_chars_) {
                            match_bucket_words(msteps, &spans[ie.end]);
                        }
                        self(self, ie.end, true);
                        msteps.pop_back();
                    }
                }
            }
        };
        mdfs(mdfs, u, false);

        if (use_init) {
            for (const auto & ie : init_edges[u]) {
                if (!bwd[ie.end]) continue;
                if (spans.count(ie.end)) continue;
                auto it = lattice_initial_.find(ie.init);
                if (it != lattice_initial_.end()) {
                    auto & dst = spans[ie.end];
                    const size_t take = std::min(keep, it->second.size());
                    dst.insert(dst.end(), it->second.begin(), it->second.begin() + take);
                } else if (ie.end == N) {
                    // 末尾多字母未完音节（如 chuan 未在 initial 表里）：查以该前缀开头的单字
                    auto & dst = spans[ie.end];
                    for (size_t sid = 0; sid < syllables_.size(); sid++) {
                        const std::string & s = syllables_[sid];
                        if (s.size() >= ie.init.size() && s.compare(0, ie.init.size(), ie.init) == 0) {
                            std::string sk;
                            append_syl_id(&sk, (uint16_t)sid);
                            auto lit = lattice_exact_.find(sk);
                            if (lit != lattice_exact_.end()) {
                                const size_t take = std::min(keep, lit->second.size());
                                dst.insert(dst.end(), lit->second.begin(), lit->second.begin() + take);
                            }
                        }
                    }
                }
            }
        }

        auto & out_u = lattice[u];
        out_u.reserve(spans.size());
        for (auto & kv : spans) {
            compact_lattice_words(&kv.second, keep);
            if (!kv.second.empty()) out_u.push_back({kv.first, std::move(kv.second)});
        }
    }

    // 确认词图本身从 0 能走到 N
    std::vector<char> lfwd(N + 1, 0);
    lfwd[0] = 1;
    for (size_t u = 0; u < N; u++) {
        if (!lfwd[u]) continue;
        for (const auto & sp : lattice[u]) lfwd[sp.end] = 1;
    }
    if (!lfwd[N]) return {};
    return lattice;
}

}  // namespace suzu
