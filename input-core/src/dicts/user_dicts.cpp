#include "dicts/user_dicts.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include "util/json_lite.h"

namespace suzu::input::dicts {

namespace fs = std::filesystem;

namespace {

// ---------------------------------------------------------------- 常量与安全上限

constexpr const char * kDir = "suzu_dicts";
constexpr const char * kPatchFile = "suzu_dicts.yaml";
constexpr const char * kPackPrefix = "suzu_ud_";
// 合并词库挂在这个主词典所在的方案上（补丁链在打包时接好）。桌面端是 rime_ice，安卓是 suzu（见 set_main_dict）
std::string & main_dict_name() {
    static std::string name = "rime_ice";
    return name;
}
constexpr int kComposeVersion = 1;
constexpr size_t kMaxFileBytes = 64u << 20;          // 单个文件
constexpr size_t kMaxLineBytes = 4096;
constexpr size_t kMaxEntries = 3000000;              // 解析安全上限，不是产品上限
constexpr size_t kMaxWordChars = 64;
constexpr int kMaxSegmentChars = 4;                  // 补拼音时用主词库里最长几个字的词来切分
constexpr int kSampleCount = 5;

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

fs::path P(const std::string & s) { return fs::u8path(s); }

bool read_file(const fs::path & p, std::string * out, size_t limit = kMaxFileBytes) {
    std::error_code ec;
    auto sz = fs::file_size(p, ec);
    if (ec || sz > limit) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    out->assign((size_t)sz, '\0');
    in.read(out->data(), (std::streamsize)sz);
    return (size_t)in.gcount() == (size_t)sz;
}

bool write_atomic(const fs::path & p, const std::string & text) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        out.flush();
        if (!out) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, p, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool is_file(const fs::path & p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

void remove_file(const fs::path & p) {
    std::error_code ec;
    fs::remove(p, ec);
}

std::vector<std::string> split(const std::string & s, char sep) {
    std::vector<std::string> out;
    size_t a = 0;
    while (true) {
        size_t b = s.find(sep, a);
        if (b == std::string::npos) { out.push_back(s.substr(a)); break; }
        out.push_back(s.substr(a, b - a));
        a = b + 1;
    }
    return out;
}

std::string trim(const std::string & s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}

bool valid_id(const std::string & id) {
    if (id.empty() || id.size() > 40 || id[0] < 'a' || id[0] > 'z') return false;
    for (char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

bool parse_int(const std::string & s, int64_t * out) {
    if (s.empty() || s.size() > 18) return false;
    int64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    *out = v;
    return true;
}

uint64_t fnv1a(const std::string & s, uint64_t h = 1469598103934665603ULL) {
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    return h;
}

std::string hex64(uint64_t v) {
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", (unsigned long long)v);
    return b;
}

// key=value 文本（内部清单用；值里不含换行）
std::map<std::string, std::string> read_kv(const fs::path & p, std::vector<std::string> * multi = nullptr,
                                           const char * multi_key = nullptr) {
    std::map<std::string, std::string> kv;
    std::ifstream in(p, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (multi && multi_key && k == multi_key) multi->push_back(v);
        else kv[k] = v;
    }
    return kv;
}

std::string clean_value(const std::string & s) {
    std::string o;
    for (char c : s) o += (c == '\n' || c == '\r') ? ' ' : c;
    return o;
}

// ---------------------------------------------------------------- UTF-8 与编码

bool decode_utf8(const std::string & s, size_t & i, uint32_t * cp) {
    unsigned char c = (unsigned char)s[i];
    int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    if (n == 0 || i + n > s.size()) return false;
    uint32_t v = n == 1 ? c : n == 2 ? (c & 0x1f) : n == 3 ? (c & 0x0f) : (c & 0x07);
    for (int k = 1; k < n; k++) {
        unsigned char d = (unsigned char)s[i + k];
        if ((d >> 6) != 2) return false;
        v = (v << 6) | (d & 0x3f);
    }
    i += n;
    *cp = v;
    return true;
}

void append_utf8(std::string & o, uint32_t cp) {
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) { o += (char)(0xc0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3f)); }
    else if (cp < 0x10000) {
        o += (char)(0xe0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3f)); o += (char)(0x80 | (cp & 0x3f));
    } else {
        o += (char)(0xf0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3f));
        o += (char)(0x80 | ((cp >> 6) & 0x3f)); o += (char)(0x80 | (cp & 0x3f));
    }
}

bool valid_utf8(const std::string & s) {
    size_t i = 0;
    uint32_t cp;
    while (i < s.size())
        if (!decode_utf8(s, i, &cp)) return false;
    return true;
}

std::vector<uint32_t> codepoints(const std::string & s) {
    std::vector<uint32_t> out;
    size_t i = 0;
    uint32_t cp;
    while (i < s.size()) {
        if (!decode_utf8(s, i, &cp)) { out.clear(); return out; }
        out.push_back(cp);
    }
    return out;
}

bool is_han(uint32_t cp) {
    return (cp >= 0x3400 && cp <= 0x4dbf) || (cp >= 0x4e00 && cp <= 0x9fff) || (cp >= 0xf900 && cp <= 0xfaff) ||
           (cp >= 0x20000 && cp <= 0x323af) || cp == 0x3007;
}

std::string utf16_to_utf8(const unsigned char * p, size_t bytes, bool big_endian) {
    std::string o;
    for (size_t i = 0; i + 1 < bytes; i += 2) {
        uint32_t u = big_endian ? (p[i] << 8 | p[i + 1]) : (p[i] | p[i + 1] << 8);
        if (u >= 0xd800 && u <= 0xdbff && i + 3 < bytes) {
            uint32_t l = big_endian ? (p[i + 2] << 8 | p[i + 3]) : (p[i + 2] | p[i + 3] << 8);
            if (l >= 0xdc00 && l <= 0xdfff) {
                append_utf8(o, 0x10000 + ((u - 0xd800) << 10) + (l - 0xdc00));
                i += 2;
                continue;
            }
        }
        if (u == 0) break;
        append_utf8(o, u);
    }
    return o;
}

// 词：去掉首尾空白；不能含控制字符和制表符；长度有上限
bool clean_word(std::string & w) {
    w = trim(w);
    if (w.empty() || w.size() > kMaxWordChars * 4) return false;
    auto cps = codepoints(w);
    if (cps.empty() || cps.size() > kMaxWordChars) return false;
    for (uint32_t c : cps)
        if (c < 0x20 || c == 0x7f) return false;
    return true;
}

// ---------------------------------------------------------------- 解析

void parse_rime_yaml(const std::string & text, ParseResult & r) {
    r.format = "rime_yaml";
    std::istringstream in(text);
    std::string line;
    bool body = false, in_columns = false;
    std::vector<std::string> cols;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!body) {
            if (line.rfind("...", 0) == 0) { body = true; continue; }
            std::string t = trim(line);
            if (t.rfind("columns:", 0) == 0) {
                cols.clear();
                auto lb = t.find('['), rb = t.find(']');
                if (lb != std::string::npos && rb != std::string::npos && rb > lb) {   // 行内写法 [text, code, weight]
                    for (auto & c : split(t.substr(lb + 1, rb - lb - 1), ',')) if (!trim(c).empty()) cols.push_back(trim(c));
                } else {
                    in_columns = true;
                }
                continue;
            }
            if (in_columns) {
                if (t.rfind("- ", 0) == 0) { cols.push_back(trim(t.substr(2))); continue; }
                if (!t.empty()) in_columns = false;
            }
            continue;
        }
        if (line.size() > kMaxLineBytes) { r.bad_lines++; continue; }
        if (line.empty() || line[0] == '#') continue;
        auto f = split(line, '\t');
        ParsedEntry e;
        int ti = 0, ci = 1, wi = 2;
        if (!cols.empty()) {
            ti = ci = wi = -1;
            for (int k = 0; k < (int)cols.size(); k++) {
                if (cols[k] == "text") ti = k;
                else if (cols[k] == "code") ci = k;
                else if (cols[k] == "weight") wi = k;
            }
            if (ti < 0) { r.error = "unsupported_columns"; return; }
        }
        e.word = f[ti < (int)f.size() ? ti : 0];
        if (ti >= (int)f.size() || !clean_word(e.word)) { r.bad_lines++; continue; }
        if (ci >= 0 && ci < (int)f.size()) {
            std::string c = trim(f[ci]);
            int64_t num;
            // 只有两列且第二列是数字：那是“词 权重”，没有读音
            if (cols.empty() && f.size() == 2 && parse_int(c, &num)) e.weight = num;
            else if (!c.empty()) {
                e.reading = normalize_reading(c);
                if (e.reading.empty()) { r.bad_lines++; continue; }
            }
        }
        if (wi >= 0 && wi < (int)f.size()) {
            std::string w = trim(f[wi]);
            int64_t num;
            if (parse_int(w, &num)) e.weight = num;
        }
        r.entries.push_back(std::move(e));
        if (r.entries.size() > kMaxEntries) { r.error = "too_many_entries"; return; }
    }
    if (!body) r.error = "yaml_without_body";
}

// TXT 只承诺三种：一行一词；词<Tab>拼音；词<Tab>拼音<Tab>权重
void parse_txt(const std::string & text, ParseResult & r) {
    r.format = "txt";
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() > kMaxLineBytes) { r.bad_lines++; continue; }
        if (trim(line).empty() || line[0] == '#') continue;
        auto f = split(line, '\t');
        if (f.size() > 3) { r.bad_lines++; continue; }
        ParsedEntry e;
        e.word = f[0];
        if (!clean_word(e.word)) { r.bad_lines++; continue; }
        if (f.size() >= 2 && !trim(f[1]).empty()) {
            e.reading = normalize_reading(f[1]);
            if (e.reading.empty()) { r.bad_lines++; continue; }
        }
        if (f.size() == 3) {
            int64_t num;
            if (!parse_int(trim(f[2]), &num)) { r.bad_lines++; continue; }
            e.weight = num;
        }
        r.entries.push_back(std::move(e));
        if (r.entries.size() > kMaxEntries) { r.error = "too_many_entries"; return; }
    }
}

uint16_t rd16(const std::string & b, size_t o) {
    return (uint16_t)((unsigned char)b[o] | ((unsigned char)b[o + 1] << 8));
}

// 搜狗细胞词库：拼音表在 0x1540，词条区在 0x2628（另一种文件头是 0x26C4）
void parse_scel(const std::string & b, ParseResult & r) {
    r.format = "scel";
    static const unsigned char kA[12] = {0x40, 0x15, 0, 0, 0x44, 0x43, 0x53, 0x01, 0x01, 0, 0, 0};
    static const unsigned char kB[12] = {0x40, 0x15, 0, 0, 0xd2, 0x6d, 0x53, 0x01, 0x01, 0, 0, 0};
    if (b.size() < 0x2628 + 4) { r.error = "scel_truncated"; return; }
    size_t start = 0x2628;
    if (std::memcmp(b.data(), kB, 12) == 0) start = 0x26c4;
    else if (std::memcmp(b.data(), kA, 12) != 0) { r.error = "scel_bad_header"; return; }
    r.title = utf16_to_utf8((const unsigned char *)b.data() + 0x130, 0x338 - 0x130, false);
    std::vector<std::string> py;
    size_t pos = 0x1540 + 4;
    while (pos + 4 <= start) {
        uint16_t idx = rd16(b, pos), len = rd16(b, pos + 2);
        pos += 4;
        if (pos + len > start || len == 0 || len > 64) break;
        if (idx >= py.size()) py.resize(idx + 1);
        py[idx] = utf16_to_utf8((const unsigned char *)b.data() + pos, len, false);
        pos += len;
    }
    if (py.empty()) { r.error = "scel_no_pinyin"; return; }
    pos = start;
    while (pos + 4 <= b.size()) {
        uint16_t same = rd16(b, pos), pylen = rd16(b, pos + 2);
        pos += 4;
        if (same == 0 || pos + pylen > b.size() || (pylen & 1)) break;
        std::string reading;
        bool ok = true;
        for (size_t k = 0; k < pylen; k += 2) {
            uint16_t i = rd16(b, pos + k);
            if (i >= py.size() || py[i].empty()) { ok = false; break; }
            if (!reading.empty()) reading += ' ';
            reading += py[i];
        }
        pos += pylen;
        for (uint16_t s = 0; s < same; s++) {
            if (pos + 2 > b.size()) return;
            uint16_t clen = rd16(b, pos);
            pos += 2;
            if (pos + clen + 2 > b.size()) return;
            std::string word = utf16_to_utf8((const unsigned char *)b.data() + pos, clen, false);
            pos += clen;
            uint16_t elen = rd16(b, pos);
            pos += 2;
            if (pos + elen > b.size()) return;
            int64_t freq = elen >= 2 ? rd16(b, pos) : -1;
            pos += elen;
            ParsedEntry e;
            e.word = word;
            if (!ok || !clean_word(e.word)) { r.bad_lines++; continue; }
            e.reading = normalize_reading(reading);
            e.weight = freq;
            r.entries.push_back(std::move(e));
            if (r.entries.size() > kMaxEntries) { r.error = "too_many_entries"; return; }
        }
    }
}

// ---------------------------------------------------------------- 主词库（只读本项目自己的词库包，不读外部配置）

struct MainDict {
    std::unordered_set<std::string> syllables;
    std::unordered_map<std::string, std::vector<std::pair<std::string, int64_t>>> readings;   // 只收被问到的词
    std::unordered_map<std::string, std::vector<std::pair<std::string, int64_t>>> chars;      // 单字的各个读音
    int64_t p25 = 0, p50 = 0, p90 = 0;
    std::string signature;
    bool ok = false;
};

fs::path resolve(const std::string & user_dir, const std::string & shared_dir, const std::string & rel) {
    fs::path u = P(user_dir) / P(rel);
    if (!user_dir.empty() && is_file(u)) return u;
    return P(shared_dir) / P(rel);
}

std::vector<std::string> import_tables(const std::string & text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    std::string line;
    bool inside = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("...", 0) == 0) break;
        if (line.rfind("import_tables:", 0) == 0) { inside = true; continue; }
        if (!inside) continue;
        std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        if (t.rfind("- ", 0) != 0) { if (line[0] != ' ') inside = false; continue; }
        std::string name = trim(t.substr(2));
        auto hash = name.find('#');
        if (hash != std::string::npos) name = trim(name.substr(0, hash));
        // 只接受 a/b 这样的相对名，防止穿越
        if (!name.empty() && name.find("..") == std::string::npos && name[0] != '/') out.push_back(name);
    }
    return out;
}

// want 为空指针时不收整词读音（只要音节表、单字读音与权重分位）
bool load_main(const std::string & user_dir, const std::string & shared_dir,
               const std::unordered_set<std::string> * want, MainDict * m, std::string * err) {
    const fs::path main = resolve(user_dir, shared_dir, main_dict_name() + ".dict.yaml");
    std::string text;
    if (!read_file(main, &text, 256u << 20)) { *err = "main_dict_missing"; return false; }
    std::vector<fs::path> files = {main};
    for (const std::string & t : import_tables(text)) files.push_back(resolve(user_dir, shared_dir, t + ".dict.yaml"));
    std::vector<int64_t> weights;
    uint64_t sig = fnv1a(std::to_string(kComposeVersion));
    for (const fs::path & f : files) {
        std::error_code ec;
        auto sz = fs::file_size(f, ec);
        if (ec) continue;
        sig = fnv1a(f.u8string() + "\t" + std::to_string((unsigned long long)sz), sig);
        std::ifstream in(f, std::ios::binary);
        std::string line;
        bool body = false;
        while (std::getline(in, line)) {
            if (!body) { body = line.rfind("...", 0) == 0; continue; }
            if (line.empty() || line[0] == '#') continue;
            if (line.back() == '\r') line.pop_back();
            size_t t1 = line.find('\t');
            if (t1 == std::string::npos) continue;
            size_t t2 = line.find('\t', t1 + 1);
            std::string word = line.substr(0, t1);
            std::string code = line.substr(t1 + 1, t2 == std::string::npos ? std::string::npos : t2 - t1 - 1);
            int64_t w = 0;
            if (t2 != std::string::npos) parse_int(trim(line.substr(t2 + 1)), &w);
            size_t a = 0, nsyl = 0;
            bool letters = !code.empty();
            while (a < code.size()) {
                size_t b = code.find(' ', a);
                if (b == std::string::npos) b = code.size();
                if (b > a) {
                    std::string s = code.substr(a, b - a);
                    for (char c : s) if (c < 'a' || c > 'z') letters = false;
                    if (letters) m->syllables.insert(s);
                    nsyl++;
                }
                a = b + 1;
            }
            if (!letters) continue;
            auto cps = codepoints(word);
            if (cps.size() == 1 && nsyl == 1 && is_han(cps[0])) m->chars[word].push_back({code, w});
            if (cps.size() >= 2) weights.push_back(w);
            if (want && want->count(word)) m->readings[word].push_back({code, w});
        }
    }
    if (m->syllables.empty()) { *err = "main_dict_empty"; return false; }
    if (!weights.empty()) {
        auto q = [&](double p) {
            size_t k = (size_t)(p * (double)(weights.size() - 1));
            std::nth_element(weights.begin(), weights.begin() + k, weights.end());
            return weights[k];
        };
        m->p25 = q(0.25);
        m->p50 = q(0.50);
        m->p90 = q(0.90);
    }
    for (auto & kv : m->chars)
        std::sort(kv.second.begin(), kv.second.end(), [](auto & x, auto & y) { return x.second > y.second; });
    for (auto & kv : m->readings)
        std::sort(kv.second.begin(), kv.second.end(), [](auto & x, auto & y) { return x.second > y.second; });
    m->signature = hex64(sig);
    m->ok = true;
    return true;
}

bool reading_legal(const MainDict & m, const std::string & reading, size_t han_count, size_t total_count) {
    if (reading.empty()) return false;
    auto syl = split(reading, ' ');
    for (const auto & s : syl)
        if (!m.syllables.count(s)) return false;
    // 纯汉字词：音节数要和字数相同；夹有字母、数字的词不做这项检查
    if (han_count == total_count && syl.size() != han_count) return false;
    return true;
}

// ---------------------------------------------------------------- 内部词条

struct Entry {
    std::string word, reading;
    int64_t weight = -1;
    std::string src;     // file / word / segment / char / user / none
    bool low = false;    // 低置信度
    std::string flags;   // 能力限制等标记，逗号分隔
};

std::string entry_line(const Entry & e) {
    return e.word + "\t" + e.reading + "\t" + (e.weight >= 0 ? std::to_string(e.weight) : "") + "\t" + e.src + "\t" +
           (e.low ? "low" : "high") + "\t" + e.flags + "\n";
}

bool load_entries(const fs::path & p, std::vector<Entry> * out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        auto f = split(line, '\t');
        if (f.size() < 6) continue;
        Entry e;
        e.word = f[0];
        e.reading = f[1];
        if (!parse_int(f[2], &e.weight)) e.weight = -1;
        e.src = f[3];
        e.low = f[4] == "low";
        e.flags = f[5];
        out->push_back(std::move(e));
    }
    return true;
}

bool save_entries(const fs::path & p, const std::vector<Entry> & es) {
    std::string o = "# 词\t读音\t来源权重\t读音来源\t置信度\t标记\n";
    for (const auto & e : es) o += entry_line(e);
    return write_atomic(p, o);
}

void add_flag(std::string & flags, const char * f) {
    if (!flags.empty()) flags += ',';
    flags += f;
}

// 补拼音：文件自带的合法读音 > 主词库整词读音 > 用主词库里的词切分 > 单字常用读音
void annotate(const MainDict & m, const ParsedEntry & pe, std::vector<Entry> * out) {
    Entry e;
    e.word = pe.word;
    e.weight = pe.weight;
    auto cps = codepoints(pe.word);
    size_t han = 0;
    for (uint32_t c : cps) han += is_han(c) ? 1 : 0;
    if (!pe.reading.empty()) {
        if (reading_legal(m, pe.reading, han, cps.size())) {
            e.reading = pe.reading;
            e.src = "file";
            out->push_back(e);
            return;
        }
        add_flag(e.flags, "bad_file_reading");
    }
    if (han != cps.size()) {   // 夹有非汉字又没有可用读音：补不出来
        e.src = "none";
        add_flag(e.flags, "no_reading");
        out->push_back(e);
        return;
    }
    auto it = m.readings.find(pe.word);
    if (it != m.readings.end() && !it->second.empty()) {
        e.reading = it->second[0].first;
        e.src = "word";
        out->push_back(e);
        return;
    }
    // 切分：每段是主词库里的词（2 到 kMaxSegmentChars 字）或单字；段数最少，其次单字段最少
    std::vector<std::string> ch;
    for (uint32_t c : cps) { std::string s; append_utf8(s, c); ch.push_back(s); }
    const size_t n = ch.size();
    const int INF = 1 << 28;
    std::vector<int> cost(n + 1, INF), prev(n + 1, -1);
    std::vector<std::string> seg_reading(n + 1);
    std::vector<bool> seg_low(n + 1, false);
    cost[0] = 0;
    for (size_t i = 0; i < n; i++) {
        if (cost[i] >= INF) continue;
        for (size_t len = std::min<size_t>(kMaxSegmentChars, n - i); len >= 1; len--) {
            std::string sub;
            for (size_t k = i; k < i + len; k++) sub += ch[k];
            std::string rd;
            bool low = false;
            if (len >= 2) {
                auto r = m.readings.find(sub);
                if (r == m.readings.end() || r->second.empty()) continue;
                rd = r->second[0].first;
            } else {
                auto r = m.chars.find(sub);
                if (r == m.chars.end() || r->second.empty()) continue;
                rd = r->second[0].first;
                // 多音字：次常用读音的权重不小于最常用的一成，就算拿不准
                if (r->second.size() > 1 && r->second[1].second * 10 >= r->second[0].second) low = true;
            }
            int c = cost[i] + (len >= 2 ? 10 : 11);
            if (c < cost[i + len]) {
                cost[i + len] = c;
                prev[i + len] = (int)i;
                seg_reading[i + len] = rd;
                seg_low[i + len] = low;
            }
        }
    }
    if (cost[n] >= INF) {
        e.src = "none";
        add_flag(e.flags, "no_reading");
        out->push_back(e);
        return;
    }
    std::vector<std::string> parts;
    bool low = false, all_single = true;
    for (size_t at = n; at > 0; at = (size_t)prev[at]) {
        parts.push_back(seg_reading[at]);
        if (seg_low[at]) low = true;
        if (at - (size_t)prev[at] >= 2) all_single = false;
    }
    std::reverse(parts.begin(), parts.end());
    for (const auto & p : parts) { if (!e.reading.empty()) e.reading += ' '; e.reading += p; }
    e.src = all_single ? "char" : "segment";
    e.low = low;
    out->push_back(e);
}

// 能力限制：只影响 AI 路径，不影响 Rime
void mark_limits(Entry & e) {
    auto cps = codepoints(e.word);
    if (cps.size() < 2 || cps.size() > 3) add_flag(e.flags, "ai_length");
}

// ---------------------------------------------------------------- 目录与清单

fs::path root(const std::string & user_dir) { return P(user_dir) / kDir; }

std::vector<std::string> read_enabled(const std::string & user_dir) {
    std::vector<std::string> ids;
    std::ifstream in(root(user_dir) / "enabled.txt", std::ios::binary);
    std::string line;
    std::set<std::string> seen;
    while (std::getline(in, line)) {
        std::string id = trim(line);
        if (valid_id(id) && seen.insert(id).second) ids.push_back(id);
    }
    return ids;
}

bool write_enabled(const std::string & user_dir, const std::vector<std::string> & ids) {
    std::string o;
    for (const auto & id : ids) o += id + "\n";
    return write_atomic(root(user_dir) / "enabled.txt", o);
}

bool valid_scope(const std::string & scope) {
    if (scope.rfind("staging/", 0) == 0) return valid_id(scope.substr(8));
    return valid_id(scope);
}

std::string new_id(const char * prefix) {
    std::random_device rd;
    std::mt19937_64 g(rd() ^ (uint64_t)now_ms());
    char b[48];
    std::snprintf(b, sizeof b, "%s%llx%04x", prefix, (unsigned long long)now_ms(), (unsigned)(g() & 0xffff));
    return b;
}

// 内置附加词库：导入时界面给了名录里的固定 id，manifest 记 builtin=1。早先装的没有这一项，
// 按 id 判断：外部导入的 id 由 new_id("d") 生成（d 加十六进制），内置的是名录里的名字。
bool is_builtin_dict(const std::string & id, const std::map<std::string, std::string> & man) {
    auto b = man.find("builtin");
    if (b != man.end() && b->second == "1") return true;
    if (id.size() < 9 || id[0] != 'd') return true;
    for (size_t i = 1; i < id.size(); i++)
        if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) return true;
    return false;
}

void cleanup_staging(const std::string & user_dir) {
    std::error_code ec;
    const fs::path st = root(user_dir) / "staging";
    const auto cutoff = fs::file_time_type::clock::now() - std::chrono::hours(24);
    for (fs::directory_iterator it(st, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (it->is_directory(e2) && it->last_write_time(e2) < cutoff) fs::remove_all(it->path(), e2);
    }
}

// 待确认读音（多音字推断拿不准）的处理：skip 先不进合并词库，include 按推断的读音一起合并
std::string pending_value(const std::string & v) { return v == "skip" ? "skip" : "include"; }

std::string pending_of(const std::map<std::string, std::string> & kv) {
    auto it = kv.find("pending");
    return it == kv.end() ? "include" : pending_value(it->second);
}

// 定位：supplement 补充、common 常用、source 保留来源权重（内置附加词库用）
std::string mode_value(const std::string & v) {
    return v == "common" || v == "source" ? v : "supplement";
}

std::string mode_of(const std::map<std::string, std::string> & kv) {
    auto it = kv.find("mode");
    if (it == kv.end()) return "supplement";
    return it->second == "common" || it->second == "source" ? it->second : "supplement";
}

struct Counts {
    int64_t total = 0, with_reading = 0, from_file = 0, inferred = 0, low = 0, no_reading = 0, bad_file = 0,
            ai_limited = 0, dup_main = 0, certain = 0;
};

Counts count(const std::vector<Entry> & es, const MainDict * m) {
    Counts c;
    for (const auto & e : es) {
        c.total++;
        if (!e.reading.empty()) c.with_reading++;
        if (e.src == "file" || e.src == "user") c.from_file++;
        if (e.src == "word" || e.src == "segment" || e.src == "char") c.inferred++;
        if (e.low) c.low++;
        if (!e.reading.empty() && !e.low) c.certain++;
        if (e.reading.empty()) c.no_reading++;
        if (e.flags.find("bad_file_reading") != std::string::npos) c.bad_file++;
        if (e.flags.find("ai_length") != std::string::npos) c.ai_limited++;
        if (m && !e.reading.empty()) {
            auto it = m->readings.find(e.word);
            if (it != m->readings.end())
                for (auto & r : it->second) if (r.first == e.reading) { c.dup_main++; break; }
        }
    }
    return c;
}

std::string counts_json(const Counts & c) {
    return "{\"total\":" + std::to_string(c.total) + ",\"with_reading\":" + std::to_string(c.with_reading) +
           ",\"from_file\":" + std::to_string(c.from_file) + ",\"inferred\":" + std::to_string(c.inferred) +
           ",\"low_confidence\":" + std::to_string(c.low) + ",\"no_reading\":" + std::to_string(c.no_reading) +
           ",\"bad_file_reading\":" + std::to_string(c.bad_file) + ",\"ai_limited\":" + std::to_string(c.ai_limited) +
           ",\"dup_main\":" + std::to_string(c.dup_main) + ",\"certain\":" + std::to_string(c.certain) + "}";
}

std::string entry_json(const Entry & e) {
    return "{\"word\":" + json::quote(e.word) + ",\"reading\":" + json::quote(e.reading) + ",\"source\":" +
           json::quote(e.src) + ",\"low\":" + (e.low ? "true" : "false") + ",\"flags\":" + json::quote(e.flags) + "}";
}

std::string file_stem_name(const std::string & path) {
    std::string n = P(path).filename().u8string();
    for (const char * suf : {".dict.yaml", ".yaml", ".txt", ".scel"}) {
        size_t l = std::strlen(suf);
        if (n.size() > l && n.compare(n.size() - l, l, suf) == 0) return n.substr(0, n.size() - l);
    }
    return n;
}

}  // namespace

// ---------------------------------------------------------------- 公开：解析

std::string normalize_reading(const std::string & raw) {
    std::string s;
    size_t i = 0;
    uint32_t cp;
    while (i < raw.size()) {
        if (!decode_utf8(raw, i, &cp)) return "";
        if (cp == 0xfc || cp == 0xdc) { s += 'v'; continue; }   // ü
        if (cp >= 'A' && cp <= 'Z') cp = cp - 'A' + 'a';
        if (cp >= 'a' && cp <= 'z') { s += (char)cp; continue; }
        if (cp == ':' && !s.empty() && s.back() == 'u') { s.back() = 'v'; continue; }   // u: 写法
        if (cp == ' ' || cp == '\'' || cp == '\t' || cp == '-') { s += ' '; continue; }
        return "";
    }
    std::string o;
    for (const auto & p : split(s, ' ')) {
        if (p.empty()) continue;
        if (!o.empty()) o += ' ';
        o += p;
    }
    return o;
}

ParseResult parse_bytes(const std::string & bytes, const std::string & file_name) {
    ParseResult r;
    if (bytes.size() >= 4 && (unsigned char)bytes[0] == 0x40 && (unsigned char)bytes[1] == 0x15 && bytes[2] == 0 &&
        bytes[3] == 0) {
        parse_scel(bytes, r);
        return r;
    }
    std::string text;
    if (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xef && (unsigned char)bytes[1] == 0xbb &&
        (unsigned char)bytes[2] == 0xbf) {
        text = bytes.substr(3);
    } else if (bytes.size() >= 2 && (unsigned char)bytes[0] == 0xff && (unsigned char)bytes[1] == 0xfe) {
        text = utf16_to_utf8((const unsigned char *)bytes.data() + 2, bytes.size() - 2, false);
    } else if (bytes.size() >= 2 && (unsigned char)bytes[0] == 0xfe && (unsigned char)bytes[1] == 0xff) {
        text = utf16_to_utf8((const unsigned char *)bytes.data() + 2, bytes.size() - 2, true);
    } else {
        text = bytes;
    }
    if (!valid_utf8(text)) { r.error = "unsupported_encoding"; return r; }
    bool yaml = file_name.size() > 5 && file_name.compare(file_name.size() - 5, 5, ".yaml") == 0;
    if (!yaml) {
        // 内容像 Rime 词典（开头有 --- 且后面有 ...）也按 YAML 读
        std::istringstream in(text);
        std::string line;
        bool dash = false;
        for (int k = 0; k < 64 && std::getline(in, line); k++) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line == "---") dash = true;
            if (dash && line.rfind("...", 0) == 0) { yaml = true; break; }
        }
    }
    if (yaml) parse_rime_yaml(text, r);
    else parse_txt(text, r);
    return r;
}

// ---------------------------------------------------------------- 公开：设置 App 侧

SuzuStatus preview(const std::string & user_dir, const std::string & shared_dir, const std::string & file_path,
                   std::string * out_json) {
    std::string bytes;
    std::error_code ec;
    auto sz = fs::file_size(P(file_path), ec);
    if (ec) return SUZU_E_NOT_FOUND;
    if (sz > kMaxFileBytes) {
        *out_json = "{\"error\":\"file_too_large\"}";
        return SUZU_E_VALIDATION;
    }
    if (!read_file(P(file_path), &bytes)) return SUZU_E_IO;
    ParseResult pr = parse_bytes(bytes, P(file_path).filename().u8string());
    if (!pr.error.empty()) {
        *out_json = "{\"error\":" + json::quote(pr.error) + "}";
        return SUZU_E_VALIDATION;
    }
    if (pr.entries.empty()) {
        *out_json = "{\"error\":\"no_entries\"}";
        return SUZU_E_VALIDATION;
    }
    std::unordered_set<std::string> want;
    for (const auto & e : pr.entries) {
        want.insert(e.word);
        auto cps = codepoints(e.word);
        for (size_t i = 0; i < cps.size(); i++) {
            std::string sub;
            for (size_t len = 1; len <= (size_t)kMaxSegmentChars && i + len <= cps.size(); len++) {
                append_utf8(sub, cps[i + len - 1]);
                if (len >= 2) want.insert(sub);
            }
        }
    }
    MainDict m;
    std::string err;
    if (!load_main(user_dir, shared_dir, &want, &m, &err)) {
        *out_json = "{\"error\":" + json::quote(err) + "}";
        return SUZU_E_NOT_FOUND;
    }
    std::vector<Entry> es;
    es.reserve(pr.entries.size());
    for (const auto & pe : pr.entries) annotate(m, pe, &es);
    // 文件内去重：同词同读音只留一条（来源权重取大）；不同读音都留
    std::map<std::pair<std::string, std::string>, size_t> idx;
    std::vector<Entry> uniq;
    int64_t dup_in_file = 0;
    for (auto & e : es) {
        auto key = std::make_pair(e.word, e.reading);
        auto it = idx.find(key);
        if (it != idx.end()) {
            dup_in_file++;
            uniq[it->second].weight = std::max(uniq[it->second].weight, e.weight);
            continue;
        }
        mark_limits(e);
        idx[key] = uniq.size();
        uniq.push_back(std::move(e));
    }
    cleanup_staging(user_dir);
    const std::string token = new_id("s");
    const fs::path dir = root(user_dir) / "staging" / token;
    std::string name = !pr.title.empty() ? trim(pr.title) : file_stem_name(file_path);
    Counts c = count(uniq, &m);
    if (c.with_reading == 0) {   // 一条读音都补不出来（如编码不对却恰好是合法 UTF-8）：没有可导入的
        *out_json = "{\"error\":\"no_entries\"}";
        return SUZU_E_VALIDATION;
    }
    std::string man = "version=1\nname=" + clean_value(name) + "\nformat=" + pr.format + "\nsource=" +
                      clean_value(P(file_path).filename().u8string()) + "\nentries=" + std::to_string(uniq.size()) + "\n";
    if (!save_entries(dir / "entries.tsv", uniq) || !write_atomic(dir / "manifest.txt", man)) return SUZU_E_IO;
    std::string o = "{\"token\":" + json::quote(token) + ",\"name\":" + json::quote(name) + ",\"format\":" +
                    json::quote(pr.format) + ",\"bad_lines\":" + std::to_string(pr.bad_lines) +
                    ",\"dup_in_file\":" + std::to_string(dup_in_file) + ",\"counts\":" + counts_json(c) +
                    ",\"weights\":{\"supplement\":" + std::to_string(m.p50) + ",\"common\":" + std::to_string(m.p90) +
                    "},\"samples\":[";
    int shown = 0;
    for (const auto & e : uniq) {
        if (shown >= 8) break;
        if (e.reading.empty()) continue;
        o += (shown ? "," : "") + entry_json(e);
        shown++;
    }
    o += "]}";
    *out_json = o;
    return SUZU_OK;
}

namespace {

std::string dict_json(const std::string & user_dir, const std::string & id, bool enabled) {
    auto kv = read_kv(root(user_dir) / id / "manifest.txt");
    std::vector<Entry> es;
    load_entries(root(user_dir) / id / "entries.tsv", &es);
    Counts c = count(es, nullptr);
    return "{\"id\":" + json::quote(id) + ",\"name\":" + json::quote(kv["name"]) + ",\"format\":" +
           json::quote(kv["format"]) + ",\"source\":" + json::quote(kv["source"]) + ",\"mode\":" +
           json::quote(mode_of(kv)) + ",\"pending\":" + json::quote(pending_of(kv)) + ",\"enabled\":" +
           (enabled ? "true" : "false") + ",\"imported_at\":" +
           (kv["imported_at"].empty() ? "0" : kv["imported_at"]) + ",\"counts\":" + counts_json(c) + "}";
}

}  // namespace

SuzuStatus commit(const std::string & user_dir, const std::string & shared_dir, const std::string & token,
                  const std::string & options_json, std::string * out_json) {
    if (!valid_id(token)) return SUZU_E_INVALID_ARGUMENT;
    std::vector<std::pair<std::string, json::Value>> opts;
    std::string perr;
    if (!options_json.empty() && !json::parse_flat_object(options_json, &opts, &perr)) return SUZU_E_INVALID_ARGUMENT;
    const fs::path st = root(user_dir) / "staging" / token;
    if (!is_file(st / "manifest.txt") || !is_file(st / "entries.tsv")) return SUZU_E_NOT_FOUND;
    auto kv = read_kv(st / "manifest.txt");
    bool enabled = true;
    std::string fixed_id;   // 内置附加词库用名录里的 id，重新下载时替换旧的一份
    for (auto & [k, v] : opts) {
        if (k == "name" && v.kind == json::Value::String && !trim(v.str).empty()) kv["name"] = clean_value(trim(v.str));
        else if (k == "mode" && v.kind == json::Value::String) kv["mode"] = mode_value(v.str);
        else if (k == "pending" && v.kind == json::Value::String) kv["pending"] = pending_value(v.str);
        else if (k == "enabled" && v.kind == json::Value::Bool) enabled = v.b;
        else if (k == "id" && v.kind == json::Value::String) {
            if (!valid_id(v.str) || v.str == "staging") return SUZU_E_INVALID_ARGUMENT;
            fixed_id = v.str;
        }
    }
    if (kv["mode"].empty()) kv["mode"] = "supplement";
    if (!fixed_id.empty()) kv["builtin"] = "1";
    kv["imported_at"] = std::to_string(now_ms() / 1000);
    std::string man;
    for (auto & [k, v] : kv) man += k + "=" + v + "\n";
    const std::string id = fixed_id.empty() ? new_id("d") : fixed_id;
    const fs::path dst = root(user_dir) / id;
    std::error_code ec;
    if (!fixed_id.empty()) fs::remove_all(dst, ec);
    if (!write_atomic(st / "manifest.txt", man)) return SUZU_E_IO;
    fs::rename(st, dst, ec);
    if (ec) return SUZU_E_IO;
    {
        auto ids = read_enabled(user_dir);
        ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
        if (enabled) ids.push_back(id);
        if (!write_enabled(user_dir, ids)) return SUZU_E_IO;
    }
    std::string err;
    SuzuStatus s = compose(user_dir, shared_dir, &err);
    *out_json = "{\"dict\":" + dict_json(user_dir, id, enabled) + ",\"compose\":" +
                json::quote(s == SUZU_OK ? "ok" : err) + "}";
    return SUZU_OK;
}

SuzuStatus list(const std::string & user_dir, std::string * out_json) {
    auto enabled = read_enabled(user_dir);
    std::set<std::string> on(enabled.begin(), enabled.end());
    std::vector<std::pair<int64_t, std::string>> ids;
    std::error_code ec;
    for (fs::directory_iterator it(root(user_dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::string id = it->path().filename().u8string();
        if (!valid_id(id) || id == "staging" || !is_file(it->path() / "manifest.txt")) continue;
        auto kv = read_kv(it->path() / "manifest.txt");
        int64_t t = 0;
        parse_int(kv["imported_at"], &t);
        ids.push_back({t, id});
    }
    std::sort(ids.begin(), ids.end());
    std::string o = "{\"dicts\":[";
    for (size_t i = 0; i < ids.size(); i++) o += (i ? "," : "") + dict_json(user_dir, ids[i].second, on.count(ids[i].second));
    std::vector<std::string> samples;
    auto next = read_kv(root(user_dir) / "next.txt", &samples, "sample");
    auto active = read_kv(root(user_dir) / "active.txt");
    auto pending = read_kv(root(user_dir) / "pending.txt");
    auto status = read_kv(root(user_dir) / "status.txt");
    const bool has_pending = is_file(root(user_dir) / "pending.txt");
    const bool synced = next["signature"] == active["signature"] ||
                        (next["signature"].empty() && active["signature"].empty());
    // 外部导入（不含内置附加词库）的有效条数。旧记录没有这一项：启用的全是内置词库时为 0，否则给合并总数
    bool any_user_enabled = false;
    for (const auto & id : enabled) {
        if (!is_builtin_dict(id, read_kv(root(user_dir) / id / "manifest.txt"))) { any_user_enabled = true; break; }
    }
    auto user_count = [&](std::map<std::string, std::string> & kv) -> std::string {
        if (!kv["user_entries"].empty()) return kv["user_entries"];
        if (!any_user_enabled) return "0";
        return kv["entries"].empty() ? "0" : kv["entries"];
    };
    o += "],\"build\":{\"state\":" +
         json::quote(has_pending ? "building" : synced ? "ok" : "waiting") + ",\"last\":" +
         json::quote(status["state"]) + ",\"message\":" + json::quote(status["message"]) + ",\"time\":" +
         (status["time"].empty() ? "0" : status["time"]) + ",\"active_entries\":" +
         (active["entries"].empty() ? "0" : active["entries"]) + ",\"next_entries\":" +
         (next["entries"].empty() ? "0" : next["entries"]) + ",\"active_user_entries\":" + user_count(active) +
         ",\"next_user_entries\":" + user_count(next) + ",\"compose_error\":" + json::quote(next["error"]) + "}}";
    (void)pending;
    *out_json = o;
    return SUZU_OK;
}

SuzuStatus update(const std::string & user_dir, const std::string & shared_dir, const std::string & id,
                  const std::string & changes_json, std::string * out_json) {
    if (!valid_id(id) || id == "staging") return SUZU_E_INVALID_ARGUMENT;
    const fs::path dir = root(user_dir) / id;
    if (!is_file(dir / "manifest.txt")) return SUZU_E_NOT_FOUND;
    std::vector<std::pair<std::string, json::Value>> ch;
    std::string perr;
    if (!json::parse_flat_object(changes_json, &ch, &perr)) return SUZU_E_INVALID_ARGUMENT;
    auto kv = read_kv(dir / "manifest.txt");
    auto ids = read_enabled(user_dir);
    bool del = false, man_changed = false, en_changed = false;
    for (auto & [k, v] : ch) {
        if (k == "delete" && v.kind == json::Value::Bool && v.b) del = true;
        else if (k == "name" && v.kind == json::Value::String && !trim(v.str).empty()) {
            kv["name"] = clean_value(trim(v.str));
            man_changed = true;
        } else if (k == "mode" && v.kind == json::Value::String) {
            kv["mode"] = mode_value(v.str);
            man_changed = true;
        } else if (k == "pending" && v.kind == json::Value::String) {
            kv["pending"] = pending_value(v.str);
            man_changed = true;
        } else if (k == "enabled" && v.kind == json::Value::Bool) {
            auto it = std::find(ids.begin(), ids.end(), id);
            if (v.b && it == ids.end()) ids.push_back(id);
            if (!v.b && it != ids.end()) ids.erase(it);
            en_changed = true;
        }
    }
    if (del) {
        ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
        if (!write_enabled(user_dir, ids)) return SUZU_E_IO;
        std::error_code ec;
        fs::remove_all(dir, ec);
    } else {
        if (man_changed) {
            std::string man;
            for (auto & [k, v] : kv) man += k + "=" + v + "\n";
            if (!write_atomic(dir / "manifest.txt", man)) return SUZU_E_IO;
        }
        if (en_changed && !write_enabled(user_dir, ids)) return SUZU_E_IO;
    }
    std::string err;
    SuzuStatus s = compose(user_dir, shared_dir, &err);
    *out_json = "{\"compose\":" + json::quote(s == SUZU_OK ? "ok" : err) + "}";
    return SUZU_OK;
}

SuzuStatus entries(const std::string & user_dir, const std::string & scope, const std::string & filter,
                   const std::string & query, int offset, int limit, std::string * out_json) {
    if (!valid_scope(scope)) return SUZU_E_INVALID_ARGUMENT;
    std::vector<Entry> es;
    if (!load_entries(root(user_dir) / P(scope) / "entries.tsv", &es)) return SUZU_E_NOT_FOUND;
    if (offset < 0) offset = 0;
    if (limit <= 0 || limit > 1000) limit = 200;
    // 搜索：词里包含，或读音（去掉空格）里包含
    std::string q = trim(query), q_code;
    for (char c : q) if (c != ' ' && c != '\'') q_code += (char)std::tolower((unsigned char)c);
    std::string o = "{\"entries\":[";
    int matched = 0, shown = 0;
    for (const auto & e : es) {
        bool ok = filter == "all" || (filter == "low" && e.low) || (filter == "limited" && !e.flags.empty()) ||
                  (filter == "no_reading" && e.reading.empty());
        if (!ok) continue;
        if (!q.empty()) {
            std::string code = e.reading;
            code.erase(std::remove(code.begin(), code.end(), ' '), code.end());
            if (e.word.find(q) == std::string::npos && (q_code.empty() || code.find(q_code) == std::string::npos))
                continue;
        }
        if (matched++ < offset || shown >= limit) continue;
        o += (shown ? "," : "") + entry_json(e);
        shown++;
    }
    o += "],\"matched\":" + std::to_string(matched) + "}";
    *out_json = o;
    return SUZU_OK;
}

SuzuStatus set_reading(const std::string & user_dir, const std::string & shared_dir, const std::string & scope,
                       const std::string & word, const std::string & old_reading, const std::string & new_reading,
                       std::string * out_json) {
    if (!valid_scope(scope)) return SUZU_E_INVALID_ARGUMENT;
    const fs::path f = root(user_dir) / P(scope) / "entries.tsv";
    std::vector<Entry> es;
    if (!load_entries(f, &es)) return SUZU_E_NOT_FOUND;
    MainDict m;
    std::string err;
    std::unordered_set<std::string> want{word};   // 只要音节表和单字，不读整个主词库
    if (!load_main(user_dir, shared_dir, &want, &m, &err)) return SUZU_E_NOT_FOUND;
    const std::string rd = normalize_reading(new_reading);
    auto cps = codepoints(word);
    size_t han = 0;
    for (uint32_t c : cps) han += is_han(c) ? 1 : 0;
    if (!reading_legal(m, rd, han, cps.size())) {
        *out_json = "{\"error\":\"invalid_reading\"}";
        return SUZU_E_VALIDATION;
    }
    bool found = false;
    for (auto & e : es) {
        if (e.word != word || e.reading != old_reading) continue;
        e.reading = rd;
        e.src = "user";
        e.low = false;
        std::string flags;
        for (const auto & fl : split(e.flags, ','))
            if (!fl.empty() && fl != "no_reading" && fl != "bad_file_reading") add_flag(flags, fl.c_str());
        e.flags = flags;
        found = true;
        break;
    }
    if (!found) return SUZU_E_NOT_FOUND;
    if (!save_entries(f, es)) return SUZU_E_IO;
    // 不在这里重新合并：校对时一次改很多条，改完由调用方 update(id, "{}") 合并一次
    *out_json = "{\"reading\":" + json::quote(rd) + "}";
    return SUZU_OK;
}

SuzuStatus compose(const std::string & user_dir, const std::string & shared_dir, std::string * err) {
    const fs::path r = root(user_dir);
    auto ids = read_enabled(user_dir);
    struct Src { std::string id, mode; bool skip_low = false; bool builtin = false; std::vector<Entry> es; };
    std::vector<Src> srcs;
    std::unordered_set<std::string> want;
    for (const auto & id : ids) {
        Src s;
        s.id = id;
        if (!is_file(r / id / "manifest.txt")) continue;
        const auto man = read_kv(r / id / "manifest.txt");
        s.mode = mode_of(man);
        s.builtin = is_builtin_dict(id, man);
        s.skip_low = pending_of(man) == "skip";
        if (!load_entries(r / id / "entries.tsv", &s.es)) {
            *err = "read_failed:" + id;
            write_atomic(r / "next.txt", "error=" + *err + "\n" + "signature=" + hex64(fnv1a("error")) + "\n");
            return SUZU_E_IO;
        }
        for (const auto & e : s.es) if (!e.reading.empty()) want.insert(e.word);
        srcs.push_back(std::move(s));
    }
    MainDict m;
    if (!srcs.empty() && !load_main(user_dir, shared_dir, &want, &m, err)) {
        // 主词库读不出：不改 next，保留上一份有效结果
        return SUZU_E_NOT_FOUND;
    }
    // 合并：同词同码只留一条，权重取大、不累加；记下来源
    struct Out { int64_t weight = 0; std::vector<std::string> from; bool in_main = false; bool user = false; };
    std::map<std::pair<std::string, std::string>, Out> merged;
    int64_t skipped_main = 0;
    for (const auto & s : srcs) {
        const bool common = s.mode == "common";
        const bool source = s.mode == "source";
        for (const auto & e : s.es) {
            if (e.reading.empty() || (s.skip_low && e.low)) continue;
            auto cps = codepoints(e.word);
            size_t han = 0;
            for (uint32_t c : cps) han += is_han(c) ? 1 : 0;
            if (!reading_legal(m, e.reading, han, cps.size())) continue;   // 主词库换了音节表等
            int64_t main_w = -1;
            auto it = m.readings.find(e.word);
            if (it != m.readings.end())
                for (auto & rw : it->second) if (rw.first == e.reading) { main_w = std::max(main_w, rw.second); }
            // 原权重（内置附加词库，权重已按白霜的量级定好）：不压低主词库已有的词
            const int64_t own = e.weight >= 0 ? (source ? scale_source_weight(e.weight) : e.weight) : m.p50;
            if (source && main_w >= own) { skipped_main++; continue; }
            if (!common && !source && main_w >= 0) { skipped_main++; continue; }   // 补充：同词同码保持主词库原权重
            int64_t w = common ? std::max(m.p90, main_w) : source ? own : m.p50;
            auto & o = merged[{e.word, e.reading}];
            o.weight = std::max(o.weight, w);
            o.in_main = main_w >= 0;
            if (!s.builtin) o.user = true;
            if (std::find(o.from.begin(), o.from.end(), s.id) == o.from.end()) o.from.push_back(s.id);
        }
    }
    std::string body;
    std::vector<std::pair<std::string, std::string>> cand_samples;
    int64_t shared = 0, user_entries = 0;
    for (const auto & [k, o] : merged) {
        if (o.user) user_entries++;
        body += k.first + "\t" + k.second + "\t" + std::to_string(o.weight) + "\n";
        if (o.from.size() > 1) shared++;
        auto n = std::count(k.second.begin(), k.second.end(), ' ') + 1;
        if (!o.in_main && n >= 3 && n <= 5) cand_samples.push_back({k.first, k.second});
    }
    if (cand_samples.empty())
        for (const auto & [k, o] : merged) if (!o.in_main) cand_samples.push_back({k.first, k.second});
    std::vector<std::pair<std::string, std::string>> samples;
    if (!cand_samples.empty()) {
        size_t step = std::max<size_t>(1, cand_samples.size() / kSampleCount);
        for (size_t i = 0; i < cand_samples.size() && (int)samples.size() < kSampleCount; i += step)
            samples.push_back(cand_samples[i]);
    }
    const std::string sig = merged.empty() ? "" : hex64(fnv1a(body, fnv1a(m.signature)));
    std::string head = "# 由 Suzu 合并生成，请勿手改\n# signature: " + sig + "\n---\nname: suzu_ud\nversion: \"" +
                       sig + "\"\nsort: by_weight\n...\n";
    std::string txt = "signature=" + sig + "\nentries=" + std::to_string(merged.size()) + "\nuser_entries=" + std::to_string(user_entries) + "\nweight_supplement=" +
                      std::to_string(m.p50) + "\nweight_common=" + std::to_string(m.p90) + "\nskipped_main=" +
                      std::to_string(skipped_main) + "\nshared=" + std::to_string(shared) + "\ndicts=" +
                      std::to_string(srcs.size()) + "\n";
    for (auto & s : samples) {
        std::string code = s.second;
        code.erase(std::remove(code.begin(), code.end(), ' '), code.end());
        txt += "sample=" + s.first + "\t" + code + "\n";
    }
    if (!merged.empty() && !write_atomic(r / "next.dict.yaml", head + body)) { *err = "write_failed"; return SUZU_E_IO; }
    remove_file(r / "failed.txt");   // 用户改过：上次失败的那份可以再试
    if (merged.empty()) remove_file(r / "next.dict.yaml");
    if (!write_atomic(r / "next.txt", txt)) { *err = "write_failed"; return SUZU_E_IO; }
    return SUZU_OK;
}

// ---------------------------------------------------------------- 公开：输入法进程侧

namespace {

std::string patch_text(const std::string & pack) {
    return "# 由 Suzu 生成：用户导入词库的合并词库，请勿手改\npatch:\n  \"translator/packs\": [" + pack + "]\n";
}

void write_status(const std::string & user_dir, const std::string & state, const std::string & msg) {
    write_atomic(root(user_dir) / "status.txt",
                 "state=" + state + "\nmessage=" + clean_value(msg) + "\ntime=" + std::to_string(now_ms() / 1000) + "\n");
}

void remove_pack(const std::string & user_dir, const std::string & pack) {
    if (pack.empty() || !valid_id(pack)) return;
    remove_file(P(user_dir) / (pack + ".dict.yaml"));
    remove_file(P(user_dir) / "build" / (pack + ".table.bin"));
}

std::string pending_text(const Pending & p) {
    std::string o = "gen=" + std::to_string(p.gen) + "\npack=" + p.pack + "\nprev_pack=" + p.prev_pack +
                    "\nsignature=" + p.signature + "\nentries=" + std::to_string(p.entries) + "\nuser_entries=" + std::to_string(p.user_entries) + "\nstarted_ms=" +
                    std::to_string(p.started_ms) + "\n";
    for (auto & s : p.samples) o += "sample=" + s.first + "\t" + s.second + "\n";
    return o;
}

}  // namespace

bool read_pending(const std::string & user_dir, Pending * out) {
    const fs::path f = root(user_dir) / "pending.txt";
    if (!is_file(f)) return false;
    std::vector<std::string> samples;
    auto kv = read_kv(f, &samples, "sample");
    parse_int(kv["gen"], &out->gen);
    out->pack = valid_id(kv["pack"]) ? kv["pack"] : "";
    out->prev_pack = valid_id(kv["prev_pack"]) ? kv["prev_pack"] : "";
    out->signature = kv["signature"];
    parse_int(kv["entries"], &out->entries);
    if (!kv["user_entries"].empty()) parse_int(kv["user_entries"], &out->user_entries);
    parse_int(kv["started_ms"], &out->started_ms);
    out->samples.clear();
    for (auto & s : samples) {
        auto t = s.find('\t');
        if (t != std::string::npos) out->samples.push_back({s.substr(0, t), s.substr(t + 1)});
    }
    return true;
}

bool recover(const std::string & user_dir) {
    Pending p;
    if (!read_pending(user_dir, &p)) return false;
    rollback_pending(user_dir, "interrupted");
    return true;
}

bool install_next(const std::string & user_dir, Pending * out) {
    const fs::path r = root(user_dir);
    if (is_file(r / "pending.txt")) return false;
    std::vector<std::string> samples;
    auto next = read_kv(r / "next.txt", &samples, "sample");
    if (!is_file(r / "next.txt") || !next["error"].empty()) return false;
    auto active = read_kv(r / "active.txt");
    if (next["signature"] == active["signature"] && (is_file(r / "active.txt") || next["signature"].empty())) return false;
    if (is_file(r / "failed.txt") && read_kv(r / "failed.txt")["signature"] == next["signature"]) return false;   // 这份验证失败过，等用户改动后再试
    Pending p;
    int64_t last = 0;
    parse_int(active["gen"], &last);
    int64_t g2 = 0;
    parse_int(read_kv(r / "gen.txt")["gen"], &g2);
    p.gen = std::max(last, g2) + 1;
    p.signature = next["signature"];
    parse_int(next["entries"], &p.entries);
    if (!next["user_entries"].empty()) parse_int(next["user_entries"], &p.user_entries);
    p.prev_pack = valid_id(active["pack"]) ? active["pack"] : "";
    p.started_ms = now_ms();
    for (auto & s : samples) {
        auto t = s.find('\t');
        if (t != std::string::npos) p.samples.push_back({s.substr(0, t), s.substr(t + 1)});
    }
    if (p.entries > 0) {
        std::string text;
        if (!read_file(r / "next.dict.yaml", &text, 512u << 20)) return false;
        if (text.find("# signature: " + p.signature + "\n") == std::string::npos) return false;   // 正在被改写
        p.pack = std::string(kPackPrefix) + std::to_string(p.gen);
        const std::string from = "\nname: suzu_ud\n";
        auto at = text.find(from);
        if (at == std::string::npos) return false;
        text.replace(at, from.size(), "\nname: " + p.pack + "\n");
        if (!write_atomic(P(user_dir) / (p.pack + ".dict.yaml"), text)) return false;
    }
    if (!write_atomic(r / "gen.txt", "gen=" + std::to_string(p.gen) + "\n") ||
        !write_atomic(r / "pending.txt", pending_text(p)) ||
        !write_atomic(P(user_dir) / kPatchFile, patch_text(p.pack))) {
        remove_pack(user_dir, p.pack);
        remove_file(r / "pending.txt");
        return false;
    }
    write_status(user_dir, "building", "");
    if (out) *out = p;
    return true;
}

bool check_artifact(const std::string & user_dir, const Pending & p, std::string * why) {
    if (p.pack.empty()) return true;
    const fs::path t = P(user_dir) / "build" / (p.pack + ".table.bin");
    std::error_code ec;
    auto sz = fs::file_size(t, ec);
    if (ec) { *why = "table_missing"; return false; }
    if (sz < 64) { *why = "table_empty"; return false; }
    auto mt = fs::last_write_time(t, ec);
    if (ec) { *why = "table_unreadable"; return false; }
    const auto sys = std::chrono::time_point_cast<std::chrono::milliseconds>(
        mt - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    if (sys.time_since_epoch().count() + 2000 < p.started_ms) { *why = "table_stale"; return false; }
    std::ifstream in(t, std::ios::binary);
    char head[16] = {0};
    in.read(head, sizeof head);
    if (std::strncmp(head, "Rime::Table", 11) != 0) { *why = "table_bad_header"; return false; }
    return true;
}

void commit_pending(const std::string & user_dir) {
    Pending p;
    if (!read_pending(user_dir, &p)) return;
    std::string act = "gen=" + std::to_string(p.gen) + "\npack=" + p.pack + "\nsignature=" + p.signature +
                      "\nentries=" + std::to_string(p.entries) + "\n";
    if (p.user_entries >= 0) act += "user_entries=" + std::to_string(p.user_entries) + "\n";
    write_atomic(root(user_dir) / "active.txt", act);
    remove_file(root(user_dir) / "pending.txt");
    if (p.prev_pack != p.pack) remove_pack(user_dir, p.prev_pack);
    write_status(user_dir, "ok", "");
}

bool rollback_pending(const std::string & user_dir, const std::string & reason) {
    Pending p;
    if (!read_pending(user_dir, &p)) return false;
    auto active = read_kv(root(user_dir) / "active.txt");
    const std::string keep = valid_id(active["pack"]) ? active["pack"] : "";
    write_atomic(P(user_dir) / kPatchFile, patch_text(keep));
    if (p.pack != keep) remove_pack(user_dir, p.pack);
    remove_file(root(user_dir) / "pending.txt");
    write_atomic(root(user_dir) / "failed.txt", "signature=" + p.signature + "\n");
    write_status(user_dir, "failed", reason);
    return p.pack != keep;
}

namespace {
std::mutex g_weight_map_mu;
std::vector<std::pair<double, double>> g_weight_map;
}  // namespace

void set_source_weight_map(const std::vector<std::pair<double, double>> & points) {
    bool ok = points.size() >= 2 && points.size() <= 64;
    for (size_t i = 0; ok && i < points.size(); i++) {
        const auto & [x, y] = points[i];
        if (!std::isfinite(x) || !std::isfinite(y) || x < 0 || y < 0) ok = false;
        else if (i > 0 && (x <= points[i - 1].first || y < points[i - 1].second)) ok = false;
    }
    std::lock_guard<std::mutex> lk(g_weight_map_mu);
    g_weight_map = ok ? points : std::vector<std::pair<double, double>>{};
}

int64_t scale_source_weight(int64_t w) {
    std::vector<std::pair<double, double>> map;
    {
        std::lock_guard<std::mutex> lk(g_weight_map_mu);
        map = g_weight_map;
    }
    if (map.empty() || w < 0) return w;
    const double x = (double)w;
    double y;
    if (x <= map.front().first) y = map.front().second;
    else if (x >= map.back().first) y = map.back().second;
    else {
        size_t i = 1;
        while (map[i].first <= x) i++;
        const auto [x0, y0] = map[i - 1];
        const auto [x1, y1] = map[i];
        const double t = (std::log1p(x) - std::log1p(x0)) / (std::log1p(x1) - std::log1p(x0));
        y = y0 == y1 ? y0 : std::expm1(std::log1p(y0) + t * (std::log1p(y1) - std::log1p(y0)));
    }
    const int64_t r = (int64_t)std::llround(y);
    return y > 0 && r < 1 ? 1 : r;
}

void forget_failure(const std::string & user_dir) { remove_file(root(user_dir) / "failed.txt"); }

void set_main_dict(const std::string & name) {
    if (valid_id(name)) main_dict_name() = name;
}

const std::string & main_dict() { return main_dict_name(); }

}  // namespace suzu::input::dicts
