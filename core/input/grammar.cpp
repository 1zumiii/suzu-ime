#include "input/grammar.h"

#include <algorithm>
#include <cstring>

#include "input/mapped_file.h"

namespace suzu::input {

namespace {

constexpr char kMagic[] = "Rime::Grammar/";
constexpr size_t kHeader = 44;       // 格式名 32，校验 4，单元数 4，数组的相对偏移 4
constexpr size_t kOffsetField = 40;
constexpr int kMaxMatches = 8;       // 一次查询最多取几个前缀

uint32_t read32(const char * p) { uint32_t v; std::memcpy(&v, p, 4); return v; }

// UTF-8 解一个字；坏字节按单字节处理
uint32_t next_char(std::string_view s, size_t & i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const int n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (n == 1 || i + static_cast<size_t>(n) > s.size()) { i++; return c; }
    uint32_t u = c & (0xFFu >> (n + 1));
    for (int k = 1; k < n; k++) u = u << 6 | (static_cast<unsigned char>(s[i + static_cast<size_t>(k)]) & 0x3Fu);
    i += static_cast<size_t>(n);
    return u;
}

struct Encoded {                     // 模型内部的字编码，最多 8 个字
    char buf[40];
    int ends[9] = {0};               // 第 k 个字之后的字节数
    int chars = 0;
    void put(uint32_t u) {
        char * e = buf + ends[chars];
        if (u < 0x80) {
            *e++ = static_cast<char>(u ? u : 0xE0);
        } else if (u >= 0x4000 && u < 0xA000) {
            if ((u & 0xFF) == 0) *e++ = static_cast<char>(0xE1);
            *e++ = static_cast<char>((u >> 8) + 0x40);
            if (u & 0xFF) *e++ = static_cast<char>(u & 0xFF);
        } else {
            // 从最高位起每 7 位一组，去掉开头的空组。每个字节重复写同一组：生成模型的工具就是这样编码的，改了会查不到
            int bits = 32;
            while (bits > 0 && (u & 0xFE000000u) == 0) { bits -= 7; u <<= 7; }
            const int n = (bits + 6) / 7;
            *e++ = static_cast<char>(0xE0 | n);
            for (int k = 0; k < n; k++) *e++ = static_cast<char>((u >> 25 & 0x7F) | 0x80);
        }
        ends[++chars] = static_cast<int>(e - buf);
    }
};

}  // namespace

Grammar::~Grammar() = default;

std::shared_ptr<const Grammar> Grammar::open(const std::string & path, std::string * err, GrammarOptions opt) {
    auto fail = [&](const char * why) { if (err) *err = why; return nullptr; };
    std::shared_ptr<Grammar> g(new Grammar);
    g->map_ = std::make_unique<MappedFile>();
    if (!g->map_->open(path)) return fail("无法打开语法模型文件");
    const char * d = g->map_->data();
    if (g->map_->size() < kHeader || std::memcmp(d, kMagic, sizeof(kMagic) - 1) != 0) return fail("不是可识别的语法模型");
    const uint64_t at = kOffsetField + uint64_t{read32(d + kOffsetField)};
    g->count_ = read32(d + 36);
    if (at % 4 || g->count_ == 0 || at + uint64_t{g->count_} * 4 > g->map_->size()) return fail("语法模型文件不完整");
    g->units_ = reinterpret_cast<const uint32_t *>(d + at);
    opt.max_chars = std::clamp(opt.max_chars, 2, 9);
    g->opt_ = opt;
    return g;
}

// 双数组（darts-clone 的单元布局）：低 8 位标签，第 8 位“有值”，第 9 位起为偏移
bool Grammar::step(uint32_t & node, unsigned char c) const {
    const uint32_t u = units_[node];
    const uint32_t next = node ^ ((u >> 10) << ((u & (1u << 9)) >> 6)) ^ c;
    if (next >= count_ || (units_[next] & (0x80000000u | 0xFFu)) != c) return false;
    node = next;
    return true;
}

int Grammar::value(uint32_t node) const {
    const uint32_t u = units_[node];
    if (!(u >> 8 & 1)) return -1;
    const uint32_t leaf = node ^ ((u >> 10) << ((u & (1u << 9)) >> 6));
    return leaf < count_ ? static_cast<int>(units_[leaf] & 0x7FFFFFFFu) : -1;
}

double Grammar::score(std::string_view context, std::string_view word, bool rear) const {
    double best = opt_.none;
    if (context.empty() || word.empty()) return best;
    const int n = std::min(8, opt_.max_chars - 1);
    size_t from = context.size();
    for (int k = 0; k < n && from > 0; k++) {
        do from--; while (from > 0 && (static_cast<unsigned char>(context[from]) & 0xC0) == 0x80);
    }
    Encoded ctx, w;
    for (size_t i = from; i < context.size() && ctx.chars < n;) ctx.put(next_char(context, i));
    size_t used = 0;
    while (used < word.size() && w.chars < n) w.put(next_char(word, used));
    for (int skip = 0; skip < ctx.chars; skip++) {   // 上文从长到短
        uint32_t node = 0;
        bool ok = true;
        for (int i = ctx.ends[skip]; ok && i < ctx.ends[ctx.chars]; i++) ok = step(node, static_cast<unsigned char>(ctx.buf[i]));
        if (!ok) continue;
        int found = 0;
        for (int k = 1; k <= w.chars && found < kMaxMatches; k++) {
            for (int i = w.ends[k - 1]; ok && i < w.ends[k]; i++) ok = step(node, static_cast<unsigned char>(w.buf[i]));
            if (!ok) break;
            const int v = value(node);
            if (v < 0) continue;
            found++;
            const bool strong = ctx.chars - skip + k >= opt_.min_chars || (skip == 0 && k == w.chars);
            best = std::max(best, v / 10000.0 + (strong ? opt_.collocation : opt_.weak));
        }
    }
    if (rear && used == word.size()) {
        uint32_t node = 0;
        bool ok = true;
        for (int i = 0; ok && i < w.ends[w.chars]; i++) ok = step(node, static_cast<unsigned char>(w.buf[i]));
        if (ok && step(node, '$')) {
            const int v = value(node);
            if (v >= 0) best = std::max(best, v / 10000.0 + opt_.rear);
        }
    }
    return best;
}

namespace {

uint64_t mix(uint64_t h, std::string_view s) {      // 按 8 字节一组；长度也计入，前后两段不会混淆
    const auto step = [&](uint64_t v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; h ^= h >> 32; };
    size_t i = 0;
    uint64_t v;
    for (; i + 8 <= s.size(); i += 8) { std::memcpy(&v, s.data() + i, 8); step(v); }
    v = 0;
    if (i < s.size()) std::memcpy(&v, s.data() + i, s.size() - i);
    step(v);
    step(s.size());
    return h;
}

}  // namespace

bool GrammarScorer::score(std::string_view context, const std::vector<Request> & reqs, float * out) {
    constexpr size_t kSlots = size_t{1} << 16;       // 1 MB
    if (cache_.empty()) cache_.resize(kSlots);
    std::string before;
    uint64_t seed = 0;
    const PathNode * last = nullptr;
    for (size_t i = 0; i < reqs.size(); i++) {
        const auto & r = reqs[i];
        if (i == 0 || r.prev != last) {      // 同一条历史的请求是连着的
            last = r.prev;
            before.clear();
            if (!r.prev || !r.prev->group) before = context;
            else {
                if (r.prev->prev && r.prev->prev->group) before = r.prev->prev->text;
                before += r.prev->text;
            }
            seed = mix(1, before);
        }
        uint64_t key = mix(seed + r.last, r.text);
        key += key == 0;                     // 0 表示空位
        Slot & slot = cache_[(key >> 20) % kSlots];
        if (slot.key != key) slot = {key, static_cast<float>(grammar_->score(before, r.text, r.last)) - base_};
        out[i] = slot.value;
    }
    return true;
}

}  // namespace suzu::input
