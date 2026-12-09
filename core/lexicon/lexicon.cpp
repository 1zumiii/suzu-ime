#include "lexicon/lexicon.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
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

const Lexicon::LatGroup * Lexicon::find_group(const uint16_t * ids, size_t n) const {
    auto it = std::lower_bound(lat_groups_.begin(), lat_groups_.end(), 0, [&](const LatGroup & g, int) {
        return std::lexicographical_compare(lat_keys_.begin() + g.key_off, lat_keys_.begin() + g.key_off + g.key_n,
                                            ids, ids + n);
    });
    if (it == lat_groups_.end() || it->key_n != n ||
        !std::equal(ids, ids + n, lat_keys_.begin() + it->key_off))
        return nullptr;
    return &*it;
}

LatticeWord Lexicon::make_word(const LatWord & w) const {
    LatticeWord out;
    out.weight = w.weight;
    out.tokens.reserve(w.n);
    for (uint8_t i = 0; i < w.n; i++) {
        const uint16_t t = lat_toks_[w.tok_off + i];
        out.tokens.push_back((Token)t);
        if (t < token_text_.size()) out.text += token_text_[t];
    }
    return out;
}

void Lexicon::append_words(uint32_t begin, size_t count, std::vector<LatticeWord> * dst) const {
    for (size_t i = 0; i < count; i++) dst->push_back(make_word(lat_words_[begin + i]));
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
    lat_keys_.clear();
    lat_toks_.clear();
    lat_words_.clear();
    lat_groups_.clear();
    lat_initial_.clear();
    char_syl_.clear();
    std::vector<std::pair<int32_t, std::pair<uint16_t, uint16_t>>> raw_readings;   // 单字：词频、(字编号, 音节编号)
    token_text_.assign(vocab.size(), std::string());
    for (size_t i = 0; i < vocab.size(); i++) token_text_[i] = vocab.piece((Token)i);
    initial_ok_.assign(26, 0);
    // 词图词条：读入时音节编号和字编号按同一偏移追加进 lat_keys_ 与 lat_toks_，词条先按读入顺序进 lat_words_，
    // 读完后就地排序、分组，每组只留词频最高的 kLatticeKeepMax 条（同词频按读入顺序，偏移即读入顺序）。
    // 被丢掉的词在两个池里留下的几个编号不回收，换来不需要任何大块临时数组
    std::vector<std::pair<uint32_t, LatWord>> raw_init;   // 声母组：init_keys 的下标与单字
    std::vector<std::string> init_keys;
    std::unordered_map<std::string, uint32_t> init_key_id;
    auto init_id = [&](const std::string & k) -> uint32_t {
        auto it = init_key_id.find(k);
        if (it != init_key_id.end()) return it->second;
        const uint32_t id = (uint32_t)init_keys.size();
        init_keys.push_back(k);
        init_key_id.emplace(k, id);
        return id;
    };
    max_syllable_len_ = 0;
    {
        // 按文件大小预留临时数组（每行至少约 20 字节），避免逐条追加时倍增扩容留下大块已释放内存
        size_t bytes = 0;
        for (const auto & path : dict_files) {
            std::ifstream f(path, std::ios::binary | std::ios::ate);
            if (f) bytes += (size_t)f.tellg();
        }
        const size_t est = bytes / 20 + 1024;
        lat_words_.reserve(est);
        lat_keys_.reserve(est * 3);
        lat_toks_.reserve(est * 3);
    }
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
            for (Token t : toks) if (vocab.is_unknown(t) || t <= kBosToken || t > 0xFFFF) oov = true;
            if (oov) continue;
            auto syl = split(f[1], ' ');
            if (syl.size() != toks.size()) continue;
            const int32_t weight = f.size() >= 3 ? atoi(f[2].c_str()) : 0;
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
            const LatWord lw{(uint32_t)lat_toks_.size(), weight, (uint8_t)toks.size()};
            for (size_t i = 0; i < toks.size(); i++) {
                lat_keys_.push_back(syl_ids[i]);
                lat_toks_.push_back((uint16_t)toks[i]);
            }
            lat_words_.push_back(lw);
            if (toks.size() == 1) {
                raw_readings.push_back({weight, {(uint16_t)toks[0], syl_ids[0]}});
                const std::string & s0 = syl[0];
                raw_init.push_back({init_id(std::string(1, s0[0])), lw});
                if (is_two_letter_initial(s0, 0)) raw_init.push_back({init_id(s0.substr(0, 2)), lw});
            }
        }
    }
    if (files_read == 0 || entries_.empty()) {
        if (err) *err = "lexicon: no usable dictionary (" + std::to_string(files_read) + " files read)";
        entries_.clear();
        token_text_.clear();
        lat_keys_ = {};
        lat_toks_ = {};
        lat_words_ = {};
        return false;
    }

    // 词图分组：键相同的词按词频降序（同词频按读入顺序），按字编号去重，每组至多 kLatticeKeepMax 条
    auto by_weight = [](const LatWord & a, const LatWord & b) {
        return a.weight != b.weight ? a.weight > b.weight : a.tok_off < b.tok_off;
    };
    auto same_toks = [&](const LatWord & a, const LatWord & b) {
        return a.n == b.n && std::equal(lat_toks_.begin() + a.tok_off, lat_toks_.begin() + a.tok_off + a.n,
                                        lat_toks_.begin() + b.tok_off);
    };
    // 把 src[b, e)（已排序）里不重复的前 kLatticeKeepMax 条依次写到 lat_words_[w...]；写位置不超过读位置，可就地进行
    auto emit_group = [&](const LatWord * src, size_t b, size_t e, size_t * w) {
        const size_t start = *w;
        for (size_t j = b; j < e && *w - start < kLatticeKeepMax; j++) {
            const LatWord r = src[j];
            bool dup = false;
            for (size_t k = start; k < *w && !dup; k++) dup = same_toks(r, lat_words_[k]);
            if (!dup) lat_words_[(*w)++] = r;
        }
        return (uint32_t)(*w - start);
    };
    {
        // 键与字编号同偏移：词的音节键就是 lat_keys_[tok_off, tok_off + n)
        auto key_less = [&](const LatWord & a, const LatWord & b) {
            return std::lexicographical_compare(lat_keys_.begin() + a.tok_off, lat_keys_.begin() + a.tok_off + a.n,
                                                lat_keys_.begin() + b.tok_off, lat_keys_.begin() + b.tok_off + b.n);
        };
        std::sort(lat_words_.begin(), lat_words_.end(), [&](const LatWord & a, const LatWord & b) {
            if (key_less(a, b)) return true;
            if (key_less(b, a)) return false;
            return by_weight(a, b);
        });
        size_t groups = 0;
        for (size_t b = 0; b < lat_words_.size();) {
            size_t e = b + 1;
            while (e < lat_words_.size() && !key_less(lat_words_[b], lat_words_[e])) e++;
            groups++;
            b = e;
        }
        lat_groups_.reserve(groups);
        size_t w = 0;
        const size_t total = lat_words_.size();
        for (size_t b = 0; b < total;) {
            const LatWord k = lat_words_[b];
            size_t e = b + 1;
            while (e < total && !key_less(k, lat_words_[e])) e++;
            LatGroup g{k.tok_off, (uint32_t)w, k.n, 0};
            g.count = (uint8_t)emit_group(lat_words_.data(), b, e, &w);
            lat_groups_.push_back(g);
            b = e;
        }
        lat_words_.resize(w);
    }
    {
        std::sort(raw_init.begin(), raw_init.end(), [&](const auto & a, const auto & b) {
            return a.first != b.first ? a.first < b.first : by_weight(a.second, b.second);
        });
        std::vector<LatWord> grp;
        for (size_t b = 0; b < raw_init.size();) {
            size_t e = b + 1;
            while (e < raw_init.size() && raw_init[e].first == raw_init[b].first) e++;
            grp.clear();
            for (size_t j = b; j < e; j++) grp.push_back(raw_init[j].second);
            LatRange r;
            r.begin = (uint32_t)lat_words_.size();
            size_t w = lat_words_.size();
            lat_words_.resize(w + std::min(grp.size(), kLatticeKeepMax));
            r.count = emit_group(grp.data(), 0, grp.size(), &w);
            lat_words_.resize(w);
            lat_initial_[init_keys[raw_init[b].first]] = r;
            b = e;
        }
    }
    std::stable_sort(raw_readings.begin(), raw_readings.end(),
                     [](const auto & a, const auto & b) { return a.first > b.first; });
    for (const auto & r : raw_readings) {
        auto & v = char_syl_[r.second.first];
        if (v.size() < 3 && std::find(v.begin(), v.end(), r.second.second) == v.end()) v.push_back(r.second.second);
    }
    for (auto & kv : buckets_) {
        std::stable_sort(kv.second.begin(), kv.second.end(),
                         [this](uint32_t a, uint32_t b) { return entries_[a].weight > entries_[b].weight; });
        kv.second.shrink_to_fit();
    }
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

Lattice Lexicon::build_lattice(const std::string & input, int max_homophones, int max_abbrev) const {
    if (input.empty() || lat_groups_.empty() || max_homophones <= 0) return {};
    const size_t keep = std::min<size_t>((size_t)max_homophones, kLatticeKeepMax);
    const size_t keep_abbr = std::max(keep, std::min<size_t>(max_abbrev > 0 ? (size_t)max_abbrev : 0, kLatticeAbbrevMax));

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
                if (lat_initial_.count(s)) init_edges[u].push_back({u + 2, std::move(s)});
            }
            char c = clean[u];
            if (c >= 'a' && c <= 'z' && initial_ok_[(size_t)(c - 'a')]) {
                std::string s(1, c);
                if (lat_initial_.count(s)) init_edges[u].push_back({u + 1, std::move(s)});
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
            // 只收该读音同音组里保留下来的词（与全拼精确边同一批词）
            if (const LatGroup * g = find_group(x.syl, x.n)) {
                for (uint32_t k = 0; k < g->count; k++) {
                    const LatWord & lw = lat_words_[g->begin + k];
                    if (lw.n == x.n && std::equal(x.tok, x.tok + x.n, lat_toks_.begin() + lw.tok_off)) {
                        dst->push_back(make_word(lw));
                        found++;
                        break;
                    }
                }
            }
            if (found >= keep_abbr) break;
        }
    };

    Lattice lattice(N + 1);
    for (size_t u = 0; u < N; u++) {
        if (!fwd[u] || !bwd[u]) continue;
        std::map<size_t, std::vector<LatticeWord>> spans;
        uint16_t key[kLatticeMaxChars];
        size_t key_n = 0;
        int visits = 0;

        auto dfs = [&](auto && self, size_t cur, int depth) -> void {
            if (cur >= N || depth >= kLatticeMaxChars || visits >= 256) return;
            for (const auto & e : full_edges[cur]) {
                if (!bwd[e.end]) continue;
                visits++;
                if (visits > 256) return;
                key[key_n++] = e.id;
                if (const LatGroup * g = find_group(key, key_n)) {
                    append_words(g->begin, std::min<size_t>(keep, g->count), &spans[e.end]);
                }
                self(self, e.end, depth + 1);
                key_n--;
            }
        };
        dfs(dfs, u, 0);

        // 2–3 字含简拼或末尾音节前缀的词图边（如 jian+ch=坚持、tan+su=探索、c+x=查询）
        std::vector<MixStep> msteps;
        std::set<size_t> abbr_ends;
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
                    abbr_ends.insert(e.end);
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
                            abbr_ends.insert(ie.end);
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
                auto it = lat_initial_.find(ie.init);
                if (it != lat_initial_.end()) {
                    append_words(it->second.begin, std::min<size_t>(keep, it->second.count), &spans[ie.end]);
                } else if (ie.end == N) {
                    // 末尾多字母未完音节（如 chuan 未在 initial 表里）：查以该前缀开头的单字
                    auto & dst = spans[ie.end];
                    for (size_t sid = 0; sid < syllables_.size(); sid++) {
                        const std::string & s = syllables_[sid];
                        if (s.size() >= ie.init.size() && s.compare(0, ie.init.size(), ie.init) == 0) {
                            const uint16_t sk = (uint16_t)sid;
                            if (const LatGroup * g = find_group(&sk, 1)) {
                                append_words(g->begin, std::min<size_t>(keep, g->count), &dst);
                            }
                        }
                    }
                }
            }
        }

        auto & out_u = lattice[u];
        out_u.reserve(spans.size());
        for (auto & kv : spans) {
            compact_lattice_words(&kv.second, abbr_ends.count(kv.first) ? keep_abbr : keep);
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

std::vector<std::string> Lexicon::homophones(const TokenSeq & toks, size_t max) const {
    std::vector<std::string> out;
    const size_t n = toks.size();
    if (n == 0 || n > (size_t)kLatticeMaxChars || max == 0) return out;
    const std::vector<uint16_t> * rd[kLatticeMaxChars];
    for (size_t i = 0; i < n; i++) {
        if (toks[i] < 0 || toks[i] > 0xFFFF) return out;
        auto it = char_syl_.find((uint16_t)toks[i]);
        if (it == char_syl_.end() || it->second.empty()) return out;
        rd[i] = &it->second;
    }
    uint16_t ids[kLatticeMaxChars];
    size_t idx[kLatticeMaxChars] = {0};
    for (int tries = 0; tries < 81; tries++) {
        for (size_t i = 0; i < n; i++) ids[i] = (*rd[i])[idx[i]];
        if (const LatGroup * g = find_group(ids, n)) {
            auto is_orig = [&](const LatWord & w) {
                if (w.n != n) return false;
                for (size_t i = 0; i < n; i++)
                    if (lat_toks_[w.tok_off + i] != (uint16_t)toks[i]) return false;
                return true;
            };
            bool has = false;
            for (uint32_t k = 0; k < g->count && !has; k++) has = is_orig(lat_words_[g->begin + k]);
            if (has) {
                for (uint32_t k = 0; k < g->count && out.size() < max; k++) {
                    const LatWord & w = lat_words_[g->begin + k];
                    if (!is_orig(w)) out.push_back(make_word(w).text);
                }
                return out;
            }
        }
        size_t i = n;   // 下一种读音组合（逐位进位）
        bool done = true;
        while (i-- > 0) {
            if (++idx[i] < rd[i]->size()) { done = false; break; }
            idx[i] = 0;
        }
        if (done) break;
    }
    return out;
}

bool Lexicon::full_pinyin(const std::string & s) const {
    const size_t n = s.size();
    std::vector<char> ok(n + 1, 0);
    ok[0] = 1;
    for (size_t i = 0; i < n; i++) {
        if (!ok[i]) continue;
        for (size_t len = 1; len <= max_syllable_len_ && i + len <= n; len++) {
            if (syllable_id_.count(s.substr(i, len))) ok[i + len] = 1;
        }
    }
    return ok[n];
}

// 全拼加上最后一个没打完的音节（如 zhegew 的 w）：用户在正常打拼音，全小写输入时不找英文
bool Lexicon::pinyin_with_tail(const std::string & s) const {
    const size_t n = s.size();
    std::vector<char> ok(n + 1, 0);
    ok[0] = 1;
    for (size_t i = 0; i < n; i++) {
        if (!ok[i]) continue;
        for (size_t len = 1; len <= max_syllable_len_ && i + len <= n; len++) {
            if (syllable_id_.count(s.substr(i, len))) ok[i + len] = 1;
        }
    }
    if (ok[n]) return true;
    for (size_t i = 0; i < n; i++) {
        if (!ok[i] || n - i > max_syllable_len_) continue;
        const std::string tail = s.substr(i);
        for (const auto & syl : syllables_) {
            if (syl.size() > tail.size() && syl.compare(0, tail.size(), tail) == 0) return true;
        }
    }
    return false;
}

void Lexicon::load_english(const std::vector<std::string> & files) {
    en_.clear();
    for (const auto & path : files) {
        std::ifstream in(path, std::ios::binary);
        if (!in) continue;
        std::string line;
        bool body = false;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!body) {
                if (line.rfind("...", 0) == 0) body = true;
                continue;
            }
            if (line.empty() || line[0] == '#') continue;
            auto f = split(line, '\t');
            if (f.size() < 2 || f[0].empty() || f[1].empty() || f[1].size() > kEnglishMaxLen) continue;
            std::string key;
            bool ok = true;
            for (char c : f[1]) {
                if (c >= 'A' && c <= 'Z') key.push_back((char)(c - 'A' + 'a'));
                else if (c >= 'a' && c <= 'z') key.push_back(c);
                else { ok = false; break; }
            }
            if (!ok) continue;
            const int32_t w = f.size() >= 3 ? (int32_t)std::atoi(f[2].c_str()) : 0;
            auto it = en_.find(key);
            if (it == en_.end()) en_.emplace(std::move(key), std::make_pair(f[0], w));
            else if (w > it->second.second) it->second = {f[0], w};
        }
    }
}

Lattice Lexicon::build_mixed_lattice(const std::string & input, int max_homophones, int max_abbrev,
                                     const MixedOptions & opt) const {
    std::string clean, typed;
    std::vector<char> upper;
    std::vector<char> brk(input.size() + 1, 0);
    for (char c : input) {
        if (c >= 'a' && c <= 'z') {
            clean.push_back(c); typed.push_back(c); upper.push_back(0);
        } else if (c >= 'A' && c <= 'Z') {
            clean.push_back((char)(c - 'A' + 'a')); typed.push_back(c); upper.push_back(1);
        } else if (c == '\'') {
            if (!clean.empty()) brk[clean.size()] = 1;
        } else {
            return {};
        }
    }
    const size_t N = clean.size();
    const bool any_upper = std::find(upper.begin(), upper.end(), 1) != upper.end();
    if (N == 0 || N > 64 || (!any_upper && !opt.lower)) return {};
    auto crosses_break = [&](size_t u, size_t v) {
        for (size_t k = u + 1; k < v; k++) if (brk[k]) return true;
        return false;
    };

    // 英文边
    std::vector<std::map<size_t, std::vector<LatticeWord>>> spans(N);
    std::set<size_t> en_starts, en_ends;
    auto add_word = [](std::vector<LatticeWord> & dst, LatticeWord w) {
        for (const auto & x : dst) if (x.text == w.text) return;
        dst.push_back(std::move(w));
    };
    for (size_t u = 0; u < N; u++) {
        // 大写起点：大写串的开头，或大写串里紧跟小写字母的那个大写（GPTChat 的 C）；小写起点：后面紧跟大写（iPhone）
        const bool upper_start = upper[u] && (u == 0 || !upper[u - 1] || (u + 1 < N && !upper[u + 1]));
        const bool lower_start = !upper[u] && u + 1 < N && upper[u + 1] && (u == 0 || !upper[u - 1]);
        if (!upper_start && !lower_start) continue;
        for (size_t len = 1; len <= kEnglishMaxLen && u + len <= N; len++) {
            const size_t v = u + len;
            if (crosses_break(u, v)) break;
            bool has_upper = false;
            for (size_t k = u; k < v; k++) if (upper[k]) { has_upper = true; break; }
            if (!has_upper) continue;   // 全小写的在下面单独处理
            const std::string sub = typed.substr(u, len);
            auto it = en_.find(clean.substr(u, len));
            if (it != en_.end()) {
                LatticeWord w;
                w.text = sub;
                w.english = true;
                w.prior = opt.edge + opt.dict_letter * (float)len;
                if (it->second.first != sub) {
                    LatticeWord c = w;
                    c.text = it->second.first;
                    c.prior += opt.case_variant;
                    add_word(spans[u][v], std::move(c));
                }
                add_word(spans[u][v], std::move(w));
            } else if (upper_start) {
                LatticeWord w;
                w.text = sub;
                w.english = true;
                w.prior = opt.edge + opt.unk_letter * (float)len;
                add_word(spans[u][v], std::move(w));
            } else {
                continue;
            }
            en_starts.insert(u);
            en_ends.insert(v);
        }
    }
    const bool all_pinyin = !any_upper && pinyin_with_tail(clean);
    if (opt.lower && (!all_pinyin || opt.lower_ambiguous)) {
        // 高歧义英文识别（lower_ambiguous）：整串能切成全拼时，只收两端都落在音节边界上的英文词（xie|bug、ge|meeting），
        // 跨音节拼出的碎片（x|ing、l|ish）不进词图，省掉多数纯拼音输入的混输解码
        // 边界由全拼音节和词典里的小写英文词共同划分（meet|ing 这类连续英文也算）
        std::vector<char> at_start(N + 1, 1), at_end(N + 1, 1);
        if (all_pinyin) {
            const size_t span = std::max(max_syllable_len_, kEnglishMaxLen);
            auto unit = [&](size_t u, size_t v) {
                if (crosses_break(u, v)) return false;
                const std::string sub = clean.substr(u, v - u);
                if (v - u <= max_syllable_len_ && syllable_id_.count(sub)) return true;
                return v - u >= (size_t)std::max(1, opt.lower_min_len) && v - u <= kEnglishMaxLen && en_.count(sub) &&
                       !full_pinyin(sub);
            };
            std::fill(at_start.begin(), at_start.end(), 0);
            std::fill(at_end.begin(), at_end.end(), 0);
            at_start[0] = 1;
            for (size_t u = 0; u < N; u++) {
                if (!at_start[u]) continue;
                for (size_t v = u + 1; v <= N && v - u <= span; v++) if (unit(u, v)) at_start[v] = 1;
            }
            at_end[N] = 1;
            for (size_t u = N; u-- > 0;) {
                if (pinyin_with_tail(clean.substr(u))) { at_end[u] = 1; continue; }
                for (size_t v = u + 1; v <= N && v - u <= span && !at_end[u]; v++) if (at_end[v] && unit(u, v)) at_end[u] = 1;
            }
        }
        for (size_t u = 0; u < N; u++) {
            if (upper[u] || !at_start[u]) continue;
            for (size_t len = (size_t)std::max(1, opt.lower_min_len); len <= kEnglishMaxLen && u + len <= N; len++) {
                const size_t v = u + len;
                if (crosses_break(u, v)) break;
                if (upper[v - 1]) break;   // 全小写的词；含大写的已由上面处理
                const std::string sub = clean.substr(u, len);
                auto it = en_.find(sub);
                if (it == en_.end() || full_pinyin(sub) || !at_end[v]) continue;
                LatticeWord w;
                w.text = sub;
                w.english = true;
                w.prior = opt.edge + opt.dict_letter * (float)len + opt.lower_extra;
                add_word(spans[u][v], std::move(w));
                en_starts.insert(u);
                en_ends.insert(v);
            }
        }
    }
    if (en_starts.empty()) return {};

    // 中文段：起点是 0 或某条英文边的终点，终点是 N 或某条英文边的起点
    std::set<size_t> from = en_ends, to = en_starts;
    from.insert(0);
    to.insert(N);
    for (size_t a : from) {
        for (size_t b : to) {
            if (b <= a) continue;
            std::string raw;
            for (size_t k = a; k < b; k++) {
                if (k > a && brk[k]) raw.push_back('\'');
                raw.push_back(clean[k]);
            }
            Lattice sub = build_lattice(raw, max_homophones, max_abbrev);
            if (sub.empty()) continue;
            for (size_t p = 0; p < sub.size(); p++) {
                for (auto & sp : sub[p]) {
                    const size_t u = a + p, v = a + sp.end;
                    int caps = 0;
                    for (size_t k = u; k < v; k++) caps += upper[k];
                    auto & dst = spans[u][v];
                    for (auto & w : sp.words) {
                        w.prior = opt.cap_pinyin * (float)caps;
                        add_word(dst, std::move(w));
                    }
                }
            }
        }
    }

    Lattice lattice(N + 1);
    for (size_t u = 0; u < N; u++) {
        for (auto & kv : spans[u]) {
            if (!kv.second.empty()) lattice[u].push_back({kv.first, std::move(kv.second)});
        }
    }
    std::vector<char> fwd(N + 1, 0);
    fwd[0] = 1;
    for (size_t u = 0; u < N; u++) {
        if (!fwd[u]) continue;
        for (const auto & sp : lattice[u]) fwd[sp.end] = 1;
    }
    if (!fwd[N]) return {};
    return lattice;
}

}  // namespace suzu
