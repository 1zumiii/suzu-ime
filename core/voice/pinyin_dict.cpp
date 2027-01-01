#include "voice/pinyin_dict.h"

#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <numeric>
#include <unordered_map>

#include "voice/text.h"

namespace suzu::voice {

namespace {

constexpr int kFirst = 0x4E00, kChars = 0x9FFF - 0x4E00 + 1;
constexpr char kMagic[8] = {'S', 'U', 'Z', 'U', 'V', 'D', '0', '1'};

struct Header {
    char magic[8];
    uint64_t stamp;
    double log_total;
    uint32_t syllables, words, letters, char_sounds, keys, entries;
};

// 各段依次排列，起点都按 8 字节对齐
struct Layout {
    size_t names, first, text_at, freq, text, sound, char_at, char_sound, keys, key_at, entries, end;
    explicit Layout(const Header & h) {
        size_t p = sizeof(Header);
        auto take = [&](size_t n) { const size_t at = p; p = (p + n + 7) & ~size_t(7); return at; };
        names = take(size_t(h.syllables) * 8);
        first = take((kChars + 1) * 4);
        text_at = take((size_t(h.words) + 1) * 4);
        freq = take(size_t(h.words) * 4);
        text = take(size_t(h.letters) * 2);
        sound = take(size_t(h.letters) * 2);
        char_at = take((kChars + 1) * 4);
        char_sound = take(size_t(h.char_sounds) * 2);
        keys = take(size_t(h.keys) * 8);
        key_at = take((size_t(h.keys) + 1) * 4);
        entries = take(size_t(h.entries) * 8);
        end = p;
    }
};

std::pair<std::string, std::string> split_syllable(const std::string & s) {
    if (s.size() >= 2 && s[1] == 'h' && (s[0] == 'z' || s[0] == 'c' || s[0] == 's')) return {s.substr(0, 2), s.substr(2)};
    if (!s.empty() && std::strchr("bpmfdtnlgkhjqxrzcsyw", s[0])) return {s.substr(0, 1), s.substr(1)};
    return {"", s};
}

using Pairs = std::vector<std::pair<std::string, std::string>>;
const Pairs kInitials = {{"z", "zh"}, {"c", "ch"}, {"s", "sh"}, {"n", "l"}, {"f", "h"}, {"r", "l"}};
const Pairs kFinals = {{"an", "ang"}, {"en", "eng"}, {"in", "ing"}, {"ian", "iang"}, {"uan", "uang"}, {"un", "ong"}};

int step(const std::string & a, const std::string & b, const Pairs & close) {
    if (a == b) return 0;
    for (auto & [x, y] : close) if ((a == x && b == y) || (a == y && b == x)) return 1;
    return 3;
}

// 一条读音：词、音节序列、词频。读入时音节先按出现顺序编号
struct Record {
    uint32_t at, freq;
    uint8_t n;
};

}  // namespace

bool PinyinDict::load(const std::vector<std::string> & sources, const std::string & cache, std::string * err) {
    uint64_t stamp = 1469598103934665603ull;
    auto mix = [&](uint64_t v) { stamp = (stamp ^ v) * 1099511628211ull; };
    for (const auto & f : sources) {
        struct stat st {};
        if (stat(f.c_str(), &st) == 0) mix((uint64_t)st.st_size), mix((uint64_t)st.st_mtime);
        else mix(0);
    }
    if (open(cache, stamp)) return true;
    if (!build(sources, cache, stamp, err)) return false;
    if (open(cache, stamp)) return true;
    if (err) *err = "voice dictionary cache cannot be read";
    return false;
}

bool PinyinDict::build(const std::vector<std::string> & sources, const std::string & cache, uint64_t stamp, std::string * err) const {
    std::vector<Record> rec;
    std::u16string letters;
    std::vector<Syllable> sounds;
    std::unordered_map<std::string, Syllable> ids;
    std::vector<std::string> names;
    std::unordered_map<std::string, uint32_t> longer;   // 比 kMaxWord 长的词只计入总词频
    for (const auto & path : sources) {
        std::ifstream in(path, std::ios::binary);
        for (std::string line; std::getline(in, line);) {
            const size_t a = line.find('\t');
            if (a == std::string::npos || line[0] == '#') continue;
            const size_t b = std::min(line.find('\t', a + 1), line.size());
            const std::u32string w = decode(line.substr(0, a));
            if (w.empty() || !std::all_of(w.begin(), w.end(), is_han)) continue;
            std::vector<std::string> py;
            for (size_t p = a + 1; p < b;) {
                const size_t q = std::min(line.find(' ', p), b);
                if (q > p) py.push_back(line.substr(p, q - p));
                p = q + 1;
            }
            if (py.size() != w.size()) continue;
            uint64_t freq = 0;
            for (size_t p = b + 1; p < line.size() && line[p] != '\t'; p++) {
                if (line[p] < '0' || line[p] > '9') { freq = 0; break; }
                freq = std::min<uint64_t>(freq * 10 + (line[p] - '0'), 0xFFFFFFFFu);
            }
            if (w.size() > kMaxWord) {
                uint32_t & f = longer[line.substr(0, a)];
                f = std::max(f, (uint32_t)freq);
                continue;
            }
            rec.push_back({(uint32_t)letters.size(), (uint32_t)freq, (uint8_t)w.size()});
            for (char32_t c : w) letters += (char16_t)c;
            for (const auto & s : py) {
                auto [it, fresh] = ids.emplace(s, (Syllable)names.size());
                if (fresh) names.push_back(s);
                sounds.push_back(it->second);
            }
        }
    }
    if (rec.empty() || names.size() > 1000) {
        if (err) *err = rec.empty() ? "no dictionary for voice correction" : "too many syllables";
        return false;
    }
    // 音节改按字母顺序编号
    std::vector<Syllable> order(names.size()), rank(names.size());
    std::iota(order.begin(), order.end(), (Syllable)0);
    std::sort(order.begin(), order.end(), [&](Syllable x, Syllable y) { return names[x] < names[y]; });
    for (size_t i = 0; i < order.size(); i++) rank[order[i]] = (Syllable)i;
    for (auto & s : sounds) s = rank[s];

    auto text = [&](const Record & r) { return std::u16string_view(letters).substr(r.at, r.n); };
    std::stable_sort(rec.begin(), rec.end(), [&](const Record & x, const Record & y) { return text(x) < text(y); });

    std::vector<uint32_t> first(kChars + 1), text_at{0}, freq, char_at(kChars + 1);
    std::u16string out_text;
    std::vector<Syllable> out_sound, char_sound;
    std::vector<std::pair<uint64_t, Entry>> index;
    double total = 0;
    for (const auto & [w, f] : longer) total += f;
    for (size_t i = 0; i < rec.size();) {
        size_t j = i;
        std::vector<Record> readings;   // 同一个词的各个读音，按出现顺序；重复的取最大词频
        for (; j < rec.size() && text(rec[j]) == text(rec[i]); j++) {
            auto same = [&](const Record & r) { return std::equal(&sounds[r.at], &sounds[r.at] + r.n, &sounds[rec[j].at]); };
            auto it = std::find_if(readings.begin(), readings.end(), same);
            if (it == readings.end()) readings.push_back(rec[j]);
            else it->freq = std::max(it->freq, rec[j].freq);
        }
        const auto best = std::max_element(readings.begin(), readings.end(), [](auto & x, auto & y) { return x.freq < y.freq; });
        const uint32_t id = (uint32_t)freq.size();
        const int n = rec[i].n, head = letters[rec[i].at] - kFirst;
        total += best->freq;
        first[head + 1]++;
        freq.push_back(best->freq);
        out_text += text(rec[i]);
        out_sound.insert(out_sound.end(), &sounds[best->at], &sounds[best->at] + n);
        text_at.push_back((uint32_t)out_text.size());
        for (const Record & r : readings) {
            if (n > kMaxSpan || r.freq < std::max(1.0, best->freq * .02)) continue;   // 罕见读音不算
            index.push_back({key(&sounds[r.at], n), {id, r.freq}});
            if (n == 1) char_sound.push_back(sounds[r.at]), char_at[head + 1]++;
        }
        i = j;
    }
    std::partial_sum(first.begin(), first.end(), first.begin());
    std::partial_sum(char_at.begin(), char_at.end(), char_at.begin());
    // 词按编号就是按文字排序；同一读音里词频高的在前，词频相同时文字大的在前
    std::sort(index.begin(), index.end(), [](auto & x, auto & y) {
        if (x.first != y.first) return x.first < y.first;
        return x.second.freq != y.second.freq ? x.second.freq > y.second.freq : x.second.word > y.second.word;
    });
    std::vector<uint64_t> keys;
    std::vector<uint32_t> key_at;
    std::vector<Entry> entries;
    for (const auto & [k, e] : index) {
        if (keys.empty() || keys.back() != k) keys.push_back(k), key_at.push_back((uint32_t)entries.size());
        if (entries.size() - key_at.back() < kPerKey) entries.push_back(e);
    }
    key_at.push_back((uint32_t)entries.size());

    Header h{};
    std::memcpy(h.magic, kMagic, sizeof kMagic);
    h.stamp = stamp;
    h.log_total = std::log(total);
    h.syllables = (uint32_t)names.size();
    h.words = (uint32_t)freq.size();
    h.letters = (uint32_t)out_text.size();
    h.char_sounds = (uint32_t)char_sound.size();
    h.keys = (uint32_t)keys.size();
    h.entries = (uint32_t)entries.size();
    const Layout at(h);
    std::vector<char> blob(at.end);
    auto put = [&](size_t where, const void * p, size_t n) { if (n) std::memcpy(blob.data() + where, p, n); };
    put(0, &h, sizeof h);
    for (size_t i = 0; i < order.size(); i++) put(at.names + i * 8, names[order[i]].data(), std::min<size_t>(names[order[i]].size(), 7));
    put(at.first, first.data(), first.size() * 4);
    put(at.text_at, text_at.data(), text_at.size() * 4);
    put(at.freq, freq.data(), freq.size() * 4);
    put(at.text, out_text.data(), out_text.size() * 2);
    put(at.sound, out_sound.data(), out_sound.size() * 2);
    put(at.char_at, char_at.data(), char_at.size() * 4);
    put(at.char_sound, char_sound.data(), char_sound.size() * 2);
    put(at.keys, keys.data(), keys.size() * 8);
    put(at.key_at, key_at.data(), key_at.size() * 4);
    put(at.entries, entries.data(), entries.size() * 8);

    const std::string tmp = cache + ".tmp";
    FILE * f = std::fopen(tmp.c_str(), "wb");
    bool ok = f && std::fwrite(blob.data(), 1, blob.size(), f) == blob.size();
    if (f) ok = std::fclose(f) == 0 && ok;
    if (ok) ok = std::rename(tmp.c_str(), cache.c_str()) == 0;
    if (!ok) {
        std::remove(tmp.c_str());
        if (err) *err = "cannot write voice dictionary cache";
    }
    return ok;
}

bool PinyinDict::open(const std::string & cache, uint64_t stamp) {
    nn::MappedFile m;
    if (!nn::MappedFile::open_path(cache.c_str(), m, nullptr) || m.size() < sizeof(Header)) return false;
    Header h;
    std::memcpy(&h, m.data(), sizeof h);
    if (std::memcmp(h.magic, kMagic, sizeof kMagic) != 0 || h.stamp != stamp) return false;
    const Layout at(h);
    if (at.end != m.size()) return false;
    map_ = std::move(m);
    const uint8_t * p = map_.data();
    log_total_ = h.log_total;
    n_keys_ = h.keys;
    first_ = (const uint32_t *)(p + at.first);
    text_at_ = (const uint32_t *)(p + at.text_at);
    freq_ = (const uint32_t *)(p + at.freq);
    text_ = (const char16_t *)(p + at.text);
    sound_ = (const Syllable *)(p + at.sound);
    char_at_ = (const uint32_t *)(p + at.char_at);
    char_sound_ = (const Syllable *)(p + at.char_sound);
    keys_ = (const uint64_t *)(p + at.keys);
    key_at_ = (const uint32_t *)(p + at.key_at);
    entries_ = (const Entry *)(p + at.entries);

    // 只在有单字的音节之间比较
    std::vector<std::pair<Syllable, std::pair<std::string, std::string>>> single;
    for (Syllable s = 0; s < h.syllables; s++) {
        const auto r = words(key(&s, 1));
        if (r.first != r.second) single.push_back({s, split_syllable((const char *)(p + at.names + s * 8))});
    }
    near_.assign(h.syllables, {});
    for (const auto & [a, x] : single) {
        for (const auto & [b, y] : single) {
            const int d = step(x.first, y.first, kInitials) + step(x.second, y.second, kFinals);
            if (a != b && d <= 4) near_[a].push_back({d, b});
        }
        std::stable_sort(near_[a].begin(), near_[a].end(), [](auto & u, auto & v) { return u.distance < v.distance; });
    }
    return true;
}

uint64_t PinyinDict::key(const Syllable * s, int n) {
    uint64_t k = 0;
    for (int i = 0; i < n; i++) k = k << 10 | (uint64_t)(s[i] + 1);
    return k;
}

std::pair<const PinyinDict::Entry *, const PinyinDict::Entry *> PinyinDict::words(uint64_t k) const {
    const uint64_t * it = std::lower_bound(keys_, keys_ + n_keys_, k);
    if (it == keys_ + n_keys_ || *it != k) return {nullptr, nullptr};
    return {entries_ + key_at_[it - keys_], entries_ + key_at_[it - keys_ + 1]};
}

std::u32string PinyinDict::word(uint32_t i) const { return {text_ + text_at_[i], text_ + text_at_[i + 1]}; }

int PinyinDict::find(const char16_t * s, int n) const {
    const int head = s[0] - kFirst;
    if (head < 0 || head >= kChars) return -1;
    const std::u16string_view want(s, n);
    uint32_t lo = first_[head], hi = first_[head + 1];
    while (lo < hi) {
        const uint32_t mid = (lo + hi) / 2;
        const int c = std::u16string_view(text_ + text_at_[mid], text_at_[mid + 1] - text_at_[mid]).compare(want);
        if (c == 0) return (int)mid;
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    return -1;
}

std::vector<Syllable> PinyinDict::read(const std::u32string & t) const {
    const int n = (int)t.size();
    std::u16string s;
    for (char32_t c : t) s += c < 0x10000 ? (char16_t)c : u'?';
    std::vector<double> best(n + 1, -1e18);
    std::vector<int> from(n + 1), word(n + 1, -1);
    best[0] = 0;
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j <= std::min(n, i + kMaxWord); j++) {
            const int w = find(s.data() + i, j - i);
            if (w < 0 && j > i + 1) continue;
            const double v = best[i] + (w < 0 ? -20 : std::log(freq_[w] + .5) - log_total_);
            if (v > best[j]) best[j] = v, from[j] = i, word[j] = w;
        }
    }
    std::vector<Syllable> o(n, kNoSyllable);
    for (int j = n; j; j = from[j]) {
        if (word[j] >= 0) std::copy_n(sound_ + text_at_[word[j]], j - from[j], o.begin() + from[j]);
    }
    return o;
}

std::pair<const Syllable *, const Syllable *> PinyinDict::char_readings(char32_t c) const {
    if (!is_han(c)) return {nullptr, nullptr};
    return {char_sound_ + char_at_[c - kFirst], char_sound_ + char_at_[c - kFirst + 1]};
}

int PinyinDict::char_distance(char32_t a, char32_t b) const {
    int r = 9;
    const auto [a0, a1] = char_readings(a);
    const auto [b0, b1] = char_readings(b);
    for (auto x = a0; x != a1; ++x) {
        for (auto y = b0; y != b1; ++y) {
            if (*x == *y) return 0;
            for (const Near & k : near_[*x]) if (k.syllable == *y) r = std::min(r, k.distance);
        }
    }
    return r;
}

}  // namespace suzu::voice
