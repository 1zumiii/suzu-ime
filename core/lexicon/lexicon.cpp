#include "lexicon/lexicon.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <unordered_set>

namespace suzu {

namespace {

std::atomic<uint64_t> g_lexicon_seq{0};
std::atomic<uint64_t> g_binding_seq{0};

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

// ---------------- ModelBinding

bool ModelBinding::encode_chars(const uint16_t * c, size_t n, TokenSeq * out) const {
    out->clear();
    if (n == 0) return false;
    TokenSeq tmp;
    tmp.reserve(n);
    const Token vsize = (Token)vocab_->size();
    for (size_t i = 0; i < n; i++) {
        if (c[i] >= to_model_.size()) return false;
        const Token t = to_model_[c[i]];
        // 二次核对：映射表出错时也不会交出特殊符号、<unk>、组合词表的单方字或越界编号
        if (t <= kBosToken || t >= vsize || vocab_->is_unknown(t)) return false;
        tmp.push_back(t);
    }
    out->swap(tmp);
    return true;
}

bool ModelBinding::encode(const LatticeWord & w, TokenSeq * out) const {
    out->clear();
    if (w.english || w.lexicon_id != lexicon_id_ || w.chars.empty()) return false;
    return encode_chars(w.chars.data(), w.chars.size(), out);
}

bool ModelBinding::encode(const Lexicon & lex, uint32_t entry, TokenSeq * out) const {
    out->clear();
    if (lex.id_ != lexicon_id_ || entry >= lex.entries_.size()) return false;
    const auto & e = lex.entries_[entry];
    return encode_chars(e.tok, e.n, out);
}

bool ModelBinding::encode_text(const std::string & text, TokenSeq * out) const {
    *out = vocab_->encode(text);
    for (Token t : *out) if (t <= kBosToken || vocab_->is_unknown(t)) return false;
    return !out->empty();
}

std::shared_ptr<const ModelBinding> Lexicon::bind(std::shared_ptr<const Vocab> vocab) const {
    if (!vocab || id_ == 0) return nullptr;
    std::shared_ptr<ModelBinding> b(new ModelBinding());
    b->lexicon_id_ = id_;
    b->id_ = g_binding_seq.fetch_add(1) + 1;
    b->vocab_ = vocab;
    b->to_model_.assign(token_text_.size(), -1);
    for (size_t c = (size_t)kBosToken + 1; c < token_text_.size(); c++) {
        const Token t = vocab->find(token_text_[c]);
        // 与原实现 load 里的条件一致：<unk>、组合词表只有一方认识、特殊符号、超出 uint16 都算词表外
        if (t < 0 || vocab->is_unknown(t) || t <= kBosToken || t > 0xFFFF) continue;
        b->to_model_[c] = t;
    }
    auto ok = [&](const uint16_t * c, size_t n) {
        for (size_t i = 0; i < n; i++) if (b->to_model_[c[i]] < 0) return false;
        return true;
    };
    // 音节表：原实现只登记可编码行的音节。记下每个音节第一次出现在可编码行里的位置，还原登记顺序
    const uint64_t kNever = UINT64_MAX;
    std::vector<uint64_t> first(syllables_.size(), kNever);
    b->syl_ok_.assign(syllables_.size(), 0);
    b->group_ok_.assign(lat_groups_.size(), 0);
    for (size_t gi = 0; gi < lat_groups_.size(); gi++) {
        const LatGroup & g = lat_groups_[gi];
        for (uint32_t k = 0; k < g.count; k++) {
            const LatWord & w = lat_words_[g.begin + k];
            if (!ok(&lat_toks_[w.tok_off], w.n)) continue;
            b->group_ok_[gi] = 1;
            for (uint8_t i = 0; i < g.key_n; i++) {
                const uint16_t s = lat_keys_[g.key_off + i];
                b->syl_ok_[s] = 1;
                first[s] = std::min(first[s], ((uint64_t)w.tok_off * 2 + 1) * 16 + i);
            }
        }
    }
    for (const OrphanSyl & o : orphan_syls_) {
        if (!ok(o.chars.data(), o.chars.size())) continue;
        for (size_t i = 0; i < o.syls.size(); i++) {
            b->syl_ok_[o.syls[i]] = 1;
            first[o.syls[i]] = std::min(first[o.syls[i]], ((uint64_t)o.pos * 2) * 16 + i);
        }
    }
    b->initial_ok_.assign(26, 0);
    for (size_t s = 0; s < syllables_.size(); s++) {
        if (!b->syl_ok_[s]) continue;
        b->syl_order_.push_back((uint16_t)s);
        b->max_syl_len_ = std::max(b->max_syl_len_, syllables_[s].size());
        b->initial_ok_[(size_t)(syllables_[s][0] - 'a')] = 1;
    }
    std::stable_sort(b->syl_order_.begin(), b->syl_order_.end(),
                     [&](uint16_t x, uint16_t y) { return first[x] < first[y]; });
    for (const auto & kv : lat_initial_) {
        for (uint32_t k = 0; k < kv.second.count; k++) {
            const LatWord & w = lat_words_[kv.second.begin + k];
            if (ok(&lat_toks_[w.tok_off], w.n)) { b->initial_keys_.insert(kv.first); break; }
        }
    }
    for (const Entry & e : entries_)
        if (ok(e.tok, e.n)) { b->has_entries_ = true; break; }
    return b;
}

// ---------------- 视图辅助

int Lexicon::syl_lookup(const std::string & s, const ModelBinding * b) const {
    auto it = syllable_id_.find(s);
    if (it == syllable_id_.end() || !syl_on(it->second, b)) return -1;
    return it->second;
}

bool Lexicon::init_on(char c, const ModelBinding * b) const {
    const size_t i = (size_t)(c - 'a');
    return b ? b->initial_ok_[i] != 0 : initial_ok_[i] != 0;
}

bool Lexicon::has_initial(const std::string & key, const ModelBinding * b) const {
    if (b) return b->initial_keys_.count(key) != 0;
    return lat_initial_.count(key) != 0;
}

bool Lexicon::entry_ok(const Entry & e, const ModelBinding * b) const {
    if (!b) return true;
    for (int i = 0; i < e.n; i++) if (b->to_model_[e.tok[i]] < 0) return false;
    return true;
}

bool Lexicon::accept(const LatWord & w, const ModelBinding * b) const {
    if (!b) return true;
    for (uint8_t i = 0; i < w.n; i++)
        if (b->to_model_[lat_toks_[w.tok_off + i]] < 0) return false;
    return true;
}

const Lexicon::LatGroup * Lexicon::find_group(const uint16_t * ids, size_t n, const ModelBinding * b) const {
    auto it = std::lower_bound(lat_groups_.begin(), lat_groups_.end(), 0, [&](const LatGroup & g, int) {
        return std::lexicographical_compare(lat_keys_.begin() + g.key_off, lat_keys_.begin() + g.key_off + g.key_n,
                                            ids, ids + n);
    });
    if (it == lat_groups_.end() || it->key_n != n ||
        !std::equal(ids, ids + n, lat_keys_.begin() + it->key_off))
        return nullptr;
    if (b && !b->group_ok_[(size_t)(it - lat_groups_.begin())]) return nullptr;
    return &*it;
}

LatticeWord Lexicon::make_word(const LatWord & w) const {
    LatticeWord out;
    out.weight = w.weight;
    out.lexicon_id = id_;
    out.chars.reserve(w.n);
    for (uint8_t i = 0; i < w.n; i++) {
        const uint16_t t = lat_toks_[w.tok_off + i];
        out.chars.push_back(t);
        if (t < token_text_.size()) out.text += token_text_[t];
    }
    return out;
}

void Lexicon::append_words(uint32_t begin, size_t count, size_t keep, const ModelBinding * b,
                           std::vector<LatticeWord> * dst) const {
    size_t got = 0;
    for (size_t i = 0; i < count && got < keep; i++) {
        if (!accept(lat_words_[begin + i], b)) continue;
        dst->push_back(make_word(lat_words_[begin + i]));
        got++;
    }
}

std::vector<uint32_t> Lexicon::retained(const LatGroup & g, const ModelBinding * b) const {
    std::vector<uint32_t> out;
    for (uint32_t k = 0; k < g.count && out.size() < kLatticeKeepMax; k++)
        if (accept(lat_words_[g.begin + k], b)) out.push_back(g.begin + k);
    return out;
}

CharSeq Lexicon::lookup_chars(const std::string & text) const {
    CharSeq out;
    const unsigned char * p = (const unsigned char *)text.data();
    const unsigned char * end = p + text.size();
    while (p < end) {
        int len = Vocab::utf8_len(*p);
        if (len <= 0) len = 1;
        if (p + len > end) len = (int)(end - p);
        auto it = char_id_.find(std::string((const char *)p, (size_t)len));
        if (it == char_id_.end()) return {};
        out.push_back(it->second);
        p += len;
    }
    return out;
}

bool Lexicon::load(const std::vector<std::string> & dict_files, int min_chars, int max_chars, std::string * err) {
    id_ = 0;   // 原地重新加载时，旧视图立即失效（成功后换新代次）
    orphan_syls_.clear();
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
    char_id_.clear();
    token_text_.assign((size_t)kBosToken + 1, std::string());   // 0～2 留空，与模型词表的特殊符号同位
    // 词典字表：字第一次出现时编号。与原实现的差别：不按模型词表过滤，过滤放到 ModelBinding
    auto encode_add = [&](const std::string & text) -> TokenSeq {
        TokenSeq out;
        const unsigned char * p = (const unsigned char *)text.data();
        const unsigned char * end = p + text.size();
        while (p < end) {
            int len = Vocab::utf8_len(*p);
            if (p + len > end) len = (int)(end - p);
            std::string ch((const char *)p, (size_t)len);
            auto it = char_id_.find(ch);
            Token id;
            if (it != char_id_.end()) {
                id = it->second;
            } else {
                if (token_text_.size() > 0xFFFF) { out.push_back(0x10000); p += len; continue; }   // 超出 uint16：整词不收
                id = (Token)token_text_.size();
                token_text_.push_back(ch);
                char_id_.emplace(ch, (uint16_t)id);
            }
            out.push_back(id);
            p += len;
        }
        return out;
    };
    initial_ok_.assign(26, 0);
    // 词图词条：读入时音节编号和字编号按同一偏移追加进 lat_keys_ 与 lat_toks_，词条先按读入顺序进 lat_words_，
    // 读完后就地排序、分组、去重（同词频按读入顺序，偏移即读入顺序）。不截断：哪些词占同音名额要看模型视图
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
            if (f[0].empty() || f[0].size() > (size_t)kLatticeMaxChars * 4) continue;
            TokenSeq toks = encode_add(f[0]);
            if (toks.empty() || (int)toks.size() > kLatticeMaxChars) continue;
            bool oov = false;
            for (Token t : toks) if (t <= kBosToken || t > 0xFFFF) oov = true;   // 只剩字表溢出；模型词表外字由视图剔除
            if (oov) continue;
            auto syl = split(f[1], ' ');
            if (syl.size() != toks.size()) continue;
            const int32_t weight = f.size() >= 3 ? atoi(f[2].c_str()) : 0;
            uint16_t syl_ids[kLatticeMaxChars];
            std::string bucket_key;
            bool bad = false;
            size_t reg = 0;   // 已登记进音节表的音节数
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
                reg = i + 1;
                bucket_key.push_back(s[0]);
            }
            if (bad) {
                // 原实现：这一行的字都在词表内时，前面登记的音节留在音节表里
                if (reg > 0) {
                    OrphanSyl o;
                    for (Token t : toks) o.chars.push_back((uint16_t)t);
                    o.syls.assign(syl_ids, syl_ids + reg);
                    o.pos = (uint32_t)lat_toks_.size();
                    orphan_syls_.push_back(std::move(o));
                }
                continue;
            }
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
        orphan_syls_.clear();
        return false;
    }

    // 词图分组：键相同的词按词频降序（同词频按读入顺序），按字编号去重，不截断
    auto by_weight = [](const LatWord & a, const LatWord & b) {
        return a.weight != b.weight ? a.weight > b.weight : a.tok_off < b.tok_off;
    };
    auto same_toks = [&](const LatWord & a, const LatWord & b) {
        return a.n == b.n && std::equal(lat_toks_.begin() + a.tok_off, lat_toks_.begin() + a.tok_off + a.n,
                                        lat_toks_.begin() + b.tok_off);
    };
    // 把 src[b, e)（已排序）里不重复的词依次写到 lat_words_[w...]；写位置不超过读位置，可就地进行
    auto emit_group = [&](const LatWord * src, size_t b, size_t e, size_t * w) {
        const size_t start = *w;
        for (size_t j = b; j < e; j++) {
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
            g.count = emit_group(lat_words_.data(), b, e, &w);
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
            lat_words_.resize(w + grp.size());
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
    orphan_syls_.shrink_to_fit();
    id_ = g_lexicon_seq.fetch_add(1) + 1;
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

int Lexicon::word_weight(const std::string & text, const ModelBinding * b) const {
    if (!compatible(b)) return -1;
    const CharSeq c = lookup_chars(text);
    if ((int)c.size() < min_chars_ || (int)c.size() > max_chars_) return -1;
    if (b) for (uint16_t x : c) if (b->to_model_[x] < 0) return -1;   // 原实现只收可编码的词
    uint64_t k = hash_tokens(c.data(), c.size());
    auto it = std::lower_bound(freq_.begin(), freq_.end(), k,
                               [](const FreqEntry & a, uint64_t key) { return a.key < key; });
    return (it != freq_.end() && it->key == k) ? it->weight : -1;
}

std::string Lexicon::text(uint32_t e) const {
    const Entry & x = entries_[e];
    std::string out;
    for (int i = 0; i < x.n; i++) out += token_text_[x.tok[i]];
    return out;
}

bool Lexicon::unit_matches(const InputUnit & u, uint16_t syl) const {
    const std::string & s = syllables_[syl];
    if (!u.initial) return s == u.text;
    return s.compare(0, u.text.size(), u.text) == 0;
}

bool Lexicon::can_split_full(const std::string & s, const ModelBinding * b) const {
    // 动态规划：ok[i] 表示前 i 个字母能切成纯音节（只用视图里启用的音节）
    std::vector<char> ok(s.size() + 1, 0);
    ok[0] = 1;
    const size_t max_len = max_syl(b);
    for (size_t i = 0; i < s.size(); i++) {
        if (!ok[i]) continue;
        for (size_t len = 1; len <= max_len && i + len <= s.size(); len++)
            if (syl_lookup(s.substr(i, len), b) >= 0) ok[i + len] = 1;
    }
    return ok[s.size()] != 0;
}

void Lexicon::segment_from(const std::string & s, size_t pos, Segmentation & cur, std::vector<Segmentation> * out,
                           int max_segs, const ModelBinding * b) const {
    if ((int)out->size() >= max_segs) return;
    if (pos == s.size()) {
        if (!cur.empty()) out->push_back(cur);
        return;
    }
    if ((int)cur.size() >= max_chars_) return;
    // 完整音节（长的先试）
    for (size_t len = std::min(max_syl(b), s.size() - pos); len >= 1; len--) {
        std::string sub = s.substr(pos, len);
        if (syl_lookup(sub, b) < 0) continue;
        cur.push_back({sub, false});
        segment_from(s, pos + len, cur, out, max_segs, b);
        cur.pop_back();
    }
    // 声母：zh、ch、sh，或单个首字母。单个字母本身也是音节时（如 a、e），作为声母时匹配以它开头的音节
    if (is_two_letter_initial(s, pos)) {
        cur.push_back({s.substr(pos, 2), true});
        segment_from(s, pos + 2, cur, out, max_segs, b);
        cur.pop_back();
    }
    char c = s[pos];
    if (c >= 'a' && c <= 'z' && init_on(c, b)) {
        cur.push_back({std::string(1, c), true});
        segment_from(s, pos + 1, cur, out, max_segs, b);
        cur.pop_back();
    }
}

std::vector<Segmentation> Lexicon::segment(const std::string & input, const ModelBinding * b, bool * full_pinyin,
                                           int max_segs) const {
    // 只认小写字母与隔音符（'）；隔音符处必须断开
    std::vector<Segmentation> out;
    if (full_pinyin) *full_pinyin = false;
    if (!compatible(b)) return out;
    if (input.empty() || entries_.empty() || (b && !b->has_entries_)) return out;
    for (char c : input)
        if (!((c >= 'a' && c <= 'z') || c == '\'')) return out;
    auto parts = split(input, '\'');
    if (parts.empty()) return out;
    if (full_pinyin) {
        bool all = true;
        for (auto & p : parts) if (!can_split_full(p, b)) { all = false; break; }
        *full_pinyin = all;
    }
    std::vector<Segmentation> acc = {Segmentation{}};
    for (auto & p : parts) {
        std::vector<Segmentation> mine;
        Segmentation cur;
        segment_from(p, 0, cur, &mine, max_segs, b);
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

std::vector<uint32_t> Lexicon::match(const std::vector<Segmentation> & segs, const ModelBinding * b) const {
    std::vector<uint32_t> hits;
    if (!compatible(b)) return hits;
    for (const auto & seg : segs) {
        std::string key;
        for (const auto & u : seg) key.push_back(u.text[0]);
        auto it = buckets_.find(key);
        if (it == buckets_.end()) continue;
        for (uint32_t e : it->second) {
            const Entry & x = entries_[e];
            if (!entry_ok(x, b)) continue;
            bool ok = true;
            for (size_t i = 0; i < seg.size() && ok; i++) ok = unit_matches(seg[i], x.syl[i]);
            if (ok) hits.push_back(e);
        }
    }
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

Lattice Lexicon::build_lattice(const std::string & input, int max_homophones, int max_abbrev,
                               const ModelBinding * b) const {
    if (!compatible(b) || (b && !b->has_entries_)) return {};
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

    // 判断 sub 是否为某个合法音节的前缀（含自身）；只看视图里启用的音节
    auto is_syl_prefix = [&](const std::string & sub) -> bool {
        if (sub.empty()) return false;
        for (size_t sid = 0; sid < syllables_.size(); sid++) {
            const std::string & s = syllables_[sid];
            if (syl_on((uint16_t)sid, b) && s.size() >= sub.size() && s.compare(0, sub.size(), sub) == 0) return true;
        }
        return false;
    };
    const size_t max_len = max_syl(b);

    std::vector<std::vector<SylEdge>> full_edges(N);
    for (size_t u = 0; u < N; u++) {
        const size_t lim = std::min(max_len, N - u);
        for (size_t len = 1; len <= lim; len++) {
            if (crosses_break(u, u + len)) break;
            const int id = syl_lookup(clean.substr(u, len), b);
            if (id >= 0) full_edges[u].push_back({u + len, (uint16_t)id});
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
                if (has_initial(s, b)) init_edges[u].push_back({u + 2, std::move(s)});
            }
            char c = clean[u];
            if (c >= 'a' && c <= 'z' && init_on(c, b)) {
                std::string s(1, c);
                if (has_initial(s, b)) init_edges[u].push_back({u + 1, std::move(s)});
            }
            // 末尾未完音节（如 chuan -> chuang, tansu -> tansuo 的尾部前缀）
            if (N - u >= 2 && N - u <= max_len && !crosses_break(u, N)) {
                std::string tail = clean.substr(u, N - u);
                if (syl_lookup(tail, b) < 0 && is_syl_prefix(tail)) {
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
            if (x.n != steps.size() || !entry_ok(x, b)) continue;   // 原实现的桶里只有可编码的词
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
            // 只收该读音同音组里保留下来的词（与全拼精确边同一批词）；保留的是前 kLatticeKeepMax 个可编码词
            if (const LatGroup * g = find_group(x.syl, x.n, b)) {
                for (uint32_t k : retained(*g, b)) {
                    const LatWord & lw = lat_words_[k];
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
                if (const LatGroup * g = find_group(key, key_n, b)) {
                    append_words(g->begin, g->count, keep, b, &spans[e.end]);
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
                if (it != lat_initial_.end() && has_initial(ie.init, b)) {
                    append_words(it->second.begin, it->second.count, keep, b, &spans[ie.end]);
                } else if (ie.end == N) {
                    // 末尾多字母未完音节（如 chuan 未在 initial 表里）：查以该前缀开头的单字。
                    // 按原实现的音节登记顺序走（同词频时影响先后）
                    auto & dst = spans[ie.end];
                    auto visit = [&](uint16_t sk) {
                        const std::string & s = syllables_[sk];
                        if (s.size() >= ie.init.size() && s.compare(0, ie.init.size(), ie.init) == 0) {
                            if (const LatGroup * g = find_group(&sk, 1, b)) append_words(g->begin, g->count, keep, b, &dst);
                        }
                    };
                    if (b) for (uint16_t sk : b->syl_order_) visit(sk);
                    else for (size_t sid = 0; sid < syllables_.size(); sid++) visit((uint16_t)sid);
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

std::vector<std::string> Lexicon::homophones(const std::string & text, size_t max, const ModelBinding * b) const {
    std::vector<std::string> out;
    if (!compatible(b)) return out;
    const CharSeq toks = lookup_chars(text);
    const size_t n = toks.size();
    if (n == 0 || n > (size_t)kLatticeMaxChars || max == 0) return out;
    if (b) for (uint16_t c : toks) if (b->to_model_[c] < 0) return out;   // 原实现：词表外字编不成号，查不到读音
    const std::vector<uint16_t> * rd[kLatticeMaxChars];
    for (size_t i = 0; i < n; i++) {
        auto it = char_syl_.find(toks[i]);
        if (it == char_syl_.end() || it->second.empty()) return out;
        rd[i] = &it->second;
    }
    uint16_t ids[kLatticeMaxChars];
    size_t idx[kLatticeMaxChars] = {0};
    for (int tries = 0; tries < 81; tries++) {
        for (size_t i = 0; i < n; i++) ids[i] = (*rd[i])[idx[i]];
        if (const LatGroup * g = find_group(ids, n, b)) {
            auto is_orig = [&](const LatWord & w) {
                if (w.n != n) return false;
                for (size_t i = 0; i < n; i++)
                    if (lat_toks_[w.tok_off + i] != toks[i]) return false;
                return true;
            };
            const std::vector<uint32_t> keep = retained(*g, b);
            bool has = false;
            for (uint32_t k : keep) if (!has) has = is_orig(lat_words_[k]);
            if (has) {
                for (uint32_t k : keep) {
                    if (out.size() >= max) break;
                    const LatWord & w = lat_words_[k];
                    if (is_orig(w)) continue;
                    out.push_back(make_word(w).text);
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

bool Lexicon::full_pinyin(const std::string & s, const ModelBinding * b) const {
    return can_split_full(s, b);
}

// 全拼加上最后一个没打完的音节（如 zhegew 的 w）：用户在正常打拼音，全小写输入时不找英文
bool Lexicon::pinyin_with_tail(const std::string & s, const ModelBinding * b) const {
    const size_t n = s.size();
    const size_t max_len = max_syl(b);
    std::vector<char> ok(n + 1, 0);
    ok[0] = 1;
    for (size_t i = 0; i < n; i++) {
        if (!ok[i]) continue;
        for (size_t len = 1; len <= max_len && i + len <= n; len++) {
            if (syl_lookup(s.substr(i, len), b) >= 0) ok[i + len] = 1;
        }
    }
    if (ok[n]) return true;
    for (size_t i = 0; i < n; i++) {
        if (!ok[i] || n - i > max_len) continue;
        const std::string tail = s.substr(i);
        for (size_t sid = 0; sid < syllables_.size(); sid++) {
            const std::string & syl = syllables_[sid];
            if (syl_on((uint16_t)sid, b) && syl.size() > tail.size() && syl.compare(0, tail.size(), tail) == 0)
                return true;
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


// ---------------- LexiconSnapshot

std::shared_ptr<const LexiconSnapshot> LexiconSnapshot::make(std::shared_ptr<const Lexicon> lex,
                                                             std::shared_ptr<const ModelBinding> model) {
    if (!lex || lex->id() == 0) return nullptr;
    if (model && (!lex->compatible(model.get()) || !model->usable())) return nullptr;
    std::shared_ptr<LexiconSnapshot> s(new LexiconSnapshot());
    s->lex_ = std::move(lex);
    s->model_ = std::move(model);
    return s;
}

std::string LexiconSnapshot::cache_key() const {
    return std::to_string(lex_->id()) + ":" + (model_ ? std::to_string(model_->id()) : std::string("text"));
}

Lattice LexiconSnapshot::lattice(const std::string & input, int max_homophones, int max_abbrev,
                                 size_t * rejected) const {
    if (rejected) *rejected = 0;
    Lattice lat = lex_->build_lattice(input, max_homophones, max_abbrev, model_.get());
    if (!model_) return lat;
    for (auto & spans : lat)
        for (auto & sp : spans) {
            std::vector<LatticeWord> kept;
            kept.reserve(sp.words.size());
            for (auto & w : sp.words) {
                if (model_->encode(w, &w.tokens)) kept.push_back(std::move(w));
                else if (rejected) (*rejected)++;
            }
            sp.words.swap(kept);
        }
    return lat;
}

std::vector<Segmentation> LexiconSnapshot::segment(const std::string & input, bool * full_pinyin,
                                                   int max_segs) const {
    return lex_->segment(input, model_.get(), full_pinyin, max_segs);
}

std::vector<uint32_t> LexiconSnapshot::match(const std::vector<Segmentation> & segs) const {
    return lex_->match(segs, model_.get());
}

bool LexiconSnapshot::encode(uint32_t entry, TokenSeq * out) const {
    if (!model_) {
        if (out) out->clear();
        return false;
    }
    return model_->encode(*lex_, entry, out);
}

Lattice LexiconSnapshot::mixed_lattice(const std::string & input, int max_homophones, int max_abbrev,
                                       const MixedOptions & opt, size_t * rejected) const {
    if (rejected) *rejected = 0;
    Lattice lat = lex_->build_mixed_lattice(input, max_homophones, max_abbrev, opt, model_.get());
    if (!model_) return lat;
    // 带大写的本来就是要打英文，仍按固定分；全小写的才要和拼音读法比，按替身交给模型
    const bool lower = std::none_of(input.begin(), input.end(), [](char c) { return c >= 'A' && c <= 'Z'; });
    for (auto & spans : lat)
        for (auto & sp : spans) {
            std::vector<LatticeWord> kept;
            kept.reserve(sp.words.size());
            for (auto & w : sp.words) {
                if (w.english && lower && lex_->stand_ins_.expand(w, *model_, &kept)) continue;
                if (w.english || model_->encode(w, &w.tokens)) kept.push_back(std::move(w));
                else if (rejected) (*rejected)++;
            }
            sp.words.swap(kept);
        }
    return lat;
}

int LexiconSnapshot::word_weight(const std::string & text) const {
    return lex_->word_weight(text, model_.get());
}

std::vector<std::string> LexiconSnapshot::homophones(const std::string & text, size_t max) const {
    return lex_->homophones(text, max, model_.get());
}

Lattice Lexicon::build_mixed_lattice(const std::string & input, int max_homophones, int max_abbrev,
                                     const MixedOptions & opt, const ModelBinding * b) const {
    if (!compatible(b) || (b && !b->has_entries_)) return {};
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
    const bool all_pinyin = !any_upper && pinyin_with_tail(clean, b);
    if (opt.lower && (!all_pinyin || opt.lower_ambiguous)) {
        // 高歧义英文识别（lower_ambiguous）：整串能切成全拼时，只收两端都落在音节边界上的英文词（xie|bug、ge|meeting），
        // 跨音节拼出的碎片（x|ing、l|ish）不进词图，省掉多数纯拼音输入的混输解码
        // 边界由全拼音节和词典里的小写英文词共同划分（meet|ing 这类连续英文也算）
        std::vector<char> at_start(N + 1, 1), at_end(N + 1, 1);
        if (all_pinyin) {
            const size_t span = std::max(max_syl(b), kEnglishMaxLen);
            auto unit = [&](size_t u, size_t v) {
                if (crosses_break(u, v)) return false;
                const std::string sub = clean.substr(u, v - u);
                if (v - u <= max_syl(b) && syl_lookup(sub, b) >= 0) return true;
                return v - u >= (size_t)std::max(1, opt.lower_min_len) && v - u <= kEnglishMaxLen && en_.count(sub) &&
                       !full_pinyin(sub, b);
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
                if (pinyin_with_tail(clean.substr(u), b)) { at_end[u] = 1; continue; }
                for (size_t v = u + 1; v <= N && v - u <= span && !at_end[u]; v++) if (at_end[v] && unit(u, v)) at_end[u] = 1;
            }
        }
        for (size_t u = 0; u < N; u++) {
            if (upper[u] || !at_start[u]) continue;
            // zh、ch、sh 从中间切开：连着前一个字母能读成拼音（没打完也算）的不认，xuanzhon 不读作 xuan z|hon。前面是英文词结尾时除外
            const char before = u > 0 ? clean[u - 1] : 0;
            const bool split = clean[u] == 'h' && !brk[u] && (before == 'z' || before == 'c' || before == 's') && !upper[u - 1] && !en_ends.count(u);
            for (size_t len = (size_t)std::max(1, opt.lower_min_len); len <= kEnglishMaxLen && u + len <= N; len++) {
                const size_t v = u + len;
                if (crosses_break(u, v)) break;
                if (upper[v - 1]) break;   // 全小写的词；含大写的已由上面处理
                const std::string sub = clean.substr(u, len);
                auto it = en_.find(sub);
                if (it == en_.end() || full_pinyin(sub, b) || !at_end[v]) continue;
                if (split && pinyin_with_tail(before + sub, b)) continue;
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
        for (size_t z : to) {
            if (z <= a) continue;
            std::string raw;
            for (size_t k = a; k < z; k++) {
                if (k > a && brk[k]) raw.push_back('\'');
                raw.push_back(clean[k]);
            }
            Lattice sub = build_lattice(raw, max_homophones, max_abbrev, b);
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
