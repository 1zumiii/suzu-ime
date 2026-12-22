#include "input/word_index.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace suzu::input {

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxWord = 64;             // 一个词最多几个字

enum Section { kSyllableOff, kSyllableText, kTwo, kKeyOff, kFirstWord, kKeys, kFreq, kCharOff, kChars, kTextOff, kText };
const SectionFile::Format & format() {
    static const SectionFile::Format f{0x58444957, 2, {4, 1, 4, 4, 4, 2, 4, 4, 2, 4, 1}};
    return f;
}

int utf8_len(unsigned char c) { return c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1; }

// 编译时的中间数据：词按读入顺序，读音与字用同一偏移
struct Builder {
    struct Word { uint64_t order; uint32_t off; int32_t freq; uint8_t n; };   // order：前四个音节，先比它
    PageVector<Word> words;
    PageVector<uint16_t> keys, chars;
    std::vector<std::string> syllables, texts;
    std::unordered_map<std::string, uint16_t> syllable_id, text_id;

    static bool intern(std::string_view s, std::vector<std::string> & list, std::unordered_map<std::string, uint16_t> & ids, uint16_t & id) {
        const auto [it, fresh] = ids.try_emplace(std::string(s), static_cast<uint16_t>(list.size()));
        if (fresh) {
            if (list.size() >= 0xFFFF) { ids.erase(it); return false; }
            list.emplace_back(s);
        }
        id = it->second;
        return true;
    }

    void line(std::string_view s) {
        if (!s.empty() && s.back() == '\r') s.remove_suffix(1);
        if (s.empty() || s[0] == '#') return;
        const size_t t1 = s.find('\t');
        if (t1 == std::string_view::npos || t1 == 0 || t1 > kMaxWord * 4) return;
        const size_t t2 = std::min(s.find('\t', t1 + 1), s.size());
        const std::string_view word = s.substr(0, t1), code = s.substr(t1 + 1, t2 - t1 - 1);
        const size_t off = keys.size();
        const auto undo = [&] { keys.resize(off); chars.resize(off); };
        for (size_t p = 0; p < word.size();) {
            const size_t n = std::min<size_t>(static_cast<size_t>(utf8_len(static_cast<unsigned char>(word[p]))), word.size() - p);
            uint16_t id = 0;
            if (chars.size() - off >= kMaxWord || !intern(word.substr(p, n), texts, text_id, id)) return undo();
            chars.push_back(id);
            p += n;
        }
        const size_t n = chars.size() - off;
        if (static_cast<size_t>(std::count(code.begin(), code.end(), ' ')) + 1 != n) return undo();
        uint64_t order = 0;
        for (size_t p = 0; p <= code.size();) {
            const size_t e = std::min(code.find(' ', p), code.size());
            uint16_t id = 0;
            if (e == p || code[p] < 'a' || code[p] > 'z' || !intern(code.substr(p, e - p), syllables, syllable_id, id)) return undo();
            if (keys.size() - off < 4) order |= uint64_t{id + 1u} << (48 - 16 * (keys.size() - off));
            keys.push_back(id);
            p = e + 1;
        }
        int32_t freq = 0;
        if (t2 < s.size()) freq = std::atoi(std::string(s.substr(t2 + 1, 24)).c_str());
        words.push_back({order, static_cast<uint32_t>(off), freq, static_cast<uint8_t>(n)});
    }

    bool read(const std::string & path) {
        std::ifstream in(fs::u8path(path), std::ios::binary | std::ios::ate);
        if (!in) return false;
        PageVector<char> s(static_cast<size_t>(std::max<std::streamoff>(0, in.tellg())));
        in.seekg(0);
        in.read(s.data(), static_cast<std::streamsize>(s.size()));
        s.resize(static_cast<size_t>(std::max<std::streamsize>(0, in.gcount())));
        bool body = false;                  // 词条在 YAML 头（以 ... 结束）之后
        for (size_t p = 0; p < s.size();) {
            const auto e = static_cast<size_t>(std::find(s.begin() + static_cast<std::ptrdiff_t>(p), s.end(), '\n') - s.begin());
            const std::string_view l(s.data() + p, e - p);
            if (body) line(l);
            else body = l.substr(0, 3) == "...";
            p = e + 1;
        }
        return true;
    }

    int compare(const Word & a, const Word & b) const {   // 只比读音：字典序，较短的在前
        if (a.order != b.order) return a.order < b.order ? -1 : 1;
        for (size_t i = 4; i < a.n && i < b.n; i++)
            if (keys[a.off + i] != keys[b.off + i]) return keys[a.off + i] < keys[b.off + i] ? -1 : 1;
        return a.n == b.n ? 0 : a.n < b.n ? -1 : 1;
    }
};

}  // namespace

WordIndex::~WordIndex() = default;

std::shared_ptr<const WordIndex> WordIndex::build(const std::vector<std::string> & files, std::string * err) {
    Builder b;
    int read = 0;
    for (const auto & f : files) read += b.read(f);
    if (b.words.empty()) {
        if (err) *err = "没有可用的词典（读到 " + std::to_string(read) + " 个文件）";
        return nullptr;
    }
    std::sort(b.words.begin(), b.words.end(), [&](const Builder::Word & x, const Builder::Word & y) {
        const int c = b.compare(x, y);
        return c ? c < 0 : x.freq != y.freq ? x.freq > y.freq : x.off < y.off;
    });
    PageVector<uint32_t> two, key_off, first_word, char_off;
    PageVector<uint16_t> keys, chars;
    PageVector<int32_t> freq;
    std::vector<uint32_t> syl_off{0}, text_off{0};
    std::string syl_text, text;
    const size_t row = b.syllables.size() + 1;
    freq.reserve(b.words.size());
    char_off.reserve(b.words.size() + 1);
    keys.reserve(b.keys.size());
    chars.reserve(b.chars.size());
    for (size_t i = 0; i < b.words.size();) {
        const auto & head = b.words[i];
        const auto id = static_cast<uint32_t>(key_off.size());
        const size_t cell = b.keys[head.off] * row + (head.n > 1 ? b.keys[head.off + 1] + 1u : 0u);
        two.resize(cell + 1 > two.size() ? cell + 1 : two.size(), id);
        key_off.push_back(static_cast<uint32_t>(keys.size()));
        keys.insert(keys.end(), b.keys.begin() + head.off, b.keys.begin() + head.off + head.n);
        const size_t from = freq.size();
        first_word.push_back(static_cast<uint32_t>(from));
        for (; i < b.words.size() && b.compare(head, b.words[i]) == 0; i++) {
            const auto & w = b.words[i];
            const auto at = b.chars.begin() + w.off;
            bool dup = false;               // 同一个词只留词频最高的
            for (size_t k = from; k < freq.size() && !dup; k++) dup = std::equal(at, at + w.n, chars.begin() + char_off[k]);
            if (dup) continue;
            freq.push_back(w.freq);
            char_off.push_back(static_cast<uint32_t>(chars.size()));
            chars.insert(chars.end(), at, at + w.n);
        }
    }
    two.resize(b.syllables.size() * row + 1, static_cast<uint32_t>(key_off.size()));
    key_off.push_back(static_cast<uint32_t>(keys.size()));
    first_word.push_back(static_cast<uint32_t>(freq.size()));
    char_off.push_back(static_cast<uint32_t>(chars.size()));
    for (const auto & s : b.syllables) { syl_text += s; syl_off.push_back(static_cast<uint32_t>(syl_text.size())); }
    for (const auto & s : b.texts) { text += s; text_off.push_back(static_cast<uint32_t>(text.size())); }

    b = {};

    std::shared_ptr<WordIndex> x(new WordIndex);
    auto file = SectionFile::make(format(), {
        {syl_off.data(), syl_off.size()}, {syl_text.data(), syl_text.size()}, {two.data(), two.size()},
        {key_off.data(), key_off.size()}, {first_word.data(), first_word.size()}, {keys.data(), keys.size()},
        {freq.data(), freq.size()}, {char_off.data(), char_off.size()}, {chars.data(), chars.size()},
        {text_off.data(), text_off.size()}, {text.data(), text.size()}});
    return x->attach(std::move(file), err) ? x : nullptr;
}

bool WordIndex::attach(std::unique_ptr<SectionFile> file, std::string * err) {
    const auto fail = [&] { if (err) *err = "词典索引不完整"; return false; };
    if (!file) return false;
    const SectionFile & f = *file;
    if (f.count(kSyllableOff) < 2 || f.count(kSyllableOff) > 0x10000 || f.count(kKeyOff) < 2 || f.count(kFirstWord) != f.count(kKeyOff) ||
        f.count(kCharOff) != f.count(kFreq) + 1 || f.count(kTextOff) < 1) return fail();
    const size_t syl = f.count(kSyllableOff) - 1;
    if (f.count(kTwo) != syl * (syl + 1) + 1) return fail();
    const uint32_t * so = f.at<uint32_t>(kSyllableOff);
    for (size_t i = 0; i < syl; i++) {
        if (so[i] > so[i + 1] || so[i + 1] > f.count(kSyllableText)) return fail();
        syllables_.emplace_back(f.at<char>(kSyllableText) + so[i], so[i + 1] - so[i]);
        syllable_id_.emplace(syllables_.back(), static_cast<uint16_t>(i));
    }
    n_groups_ = f.count(kKeyOff) - 1;
    n_words_ = f.count(kFreq);
    n_keys_ = f.count(kKeys);
    n_chars_used_ = f.count(kChars);
    n_chars_ = f.count(kTextOff) - 1;
    n_text_ = f.count(kText);
    two_ = f.at<uint32_t>(kTwo);
    key_off_ = f.at<uint32_t>(kKeyOff);
    first_word_ = f.at<uint32_t>(kFirstWord);
    keys_ = f.at<uint16_t>(kKeys);
    freq_ = f.at<int32_t>(kFreq);
    char_off_ = f.at<uint32_t>(kCharOff);
    chars_ = f.at<uint16_t>(kChars);
    text_off_ = f.at<uint32_t>(kTextOff);
    text_ = f.at<char>(kText);
    file_ = std::move(file);
    return true;
}

std::shared_ptr<const WordIndex> WordIndex::open(const std::string & path, std::string * err) {
    std::shared_ptr<WordIndex> x(new WordIndex);
    return x->attach(SectionFile::open(path, format(), err), err) ? x : nullptr;
}

std::shared_ptr<const WordIndex> WordIndex::load(const std::vector<std::string> & files, const std::string & cache_dir, std::string * err) {
    return load_cached<WordIndex>(cache_name(cache_dir, "words", format(), files),
                                  [](const std::string & path) { return open(path, nullptr); }, [&] { return build(files, err); });
}

// ---------------------------------------------------------------- 查询

WordIndex::Range WordIndex::descend(Range r, uint16_t syl) const {
    const size_t n = syllables_.size(), row = n + 1;
    const auto range = [&](size_t cell, size_t next, uint8_t depth) {
        const uint32_t b = two_[cell], e = two_[next];
        return b < e && e <= n_groups_ ? Range{b, e, depth} : Range{0, 0, depth};
    };
    if (syl >= n || r.end > n_groups_) return {};
    if (r.depth == 0) return range(syl * row, (syl + 1u) * row, 1);
    const auto depth = static_cast<uint8_t>(r.depth + 1);
    if (r.empty()) return {0, 0, depth};
    if (r.depth == 1) {
        const Key k = key(r.begin);
        if (!k.n || k.at[0] >= n) return {0, 0, depth};
        const size_t cell = k.at[0] * row + syl + 1u;
        return range(cell, cell + 1, depth);
    }
    // 范围内前 depth 个音节都相同，较短的读音在前
    const auto bound = [&](uint32_t lo, uint32_t hi, uint32_t want) {   // 第一个下一音节不小于 want 的词组
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            const Key k = key(mid);
            if (k.n <= r.depth || k.at[r.depth] < want) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    };
    const uint32_t b = bound(r.begin, r.end, syl);
    return {b, bound(b, r.end, syl + 1u), depth};
}

bool WordIndex::next_syllables(Range r, SyllableSet * out) const {
    if (r.depth < 2 || r.end - r.begin > 64 || r.end > n_groups_ || syllables_.size() > out->size() * 64) return false;
    out->fill(0);
    for (uint32_t g = r.begin; g < r.end; g++) {
        const Key k = key(g);
        if (k.n > r.depth && k.at[r.depth] < syllables_.size()) (*out)[k.at[r.depth] / 64] |= uint64_t{1} << (k.at[r.depth] % 64);
    }
    return true;
}

WordIndex::WordRange WordIndex::words(Range r) const {
    if (r.empty() || r.depth == 0 || r.begin >= n_groups_) return {};
    return key(r.begin).n == r.depth ? group_words(r.begin) : WordRange{};
}

std::string WordIndex::word_text(uint32_t w) const {
    std::string s;
    if (w >= n_words_ || char_off_[w + 1] > n_chars_used_) return s;
    for (uint32_t i = char_off_[w]; i < char_off_[w + 1]; i++) {
        const uint32_t c = chars_[i];
        if (c < n_chars_ && text_off_[c] <= text_off_[c + 1] && text_off_[c + 1] <= n_text_)
            s.append(text_ + text_off_[c], text_off_[c + 1] - text_off_[c]);
    }
    return s;
}

}  // namespace suzu::input
