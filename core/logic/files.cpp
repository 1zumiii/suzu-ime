#include "logic/files.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>

#include "logic/clock.h"

namespace suzu::logic {

namespace {
constexpr long long kRotateBytes = 512 * 1024;

#ifdef _WIN32
constexpr bool kWindows = true;
#else
constexpr bool kWindows = false;
#endif

std::string shell_quote(const std::string & s) {
    std::string o = "'";
    for (char c : s) {
        if (c == '\'') o += "'\\''";
        else o += c;
    }
    return o + "'";
}

void try_gzip(const std::string & path) {
    if (kWindows) return;
    const std::string cmd = "gzip -f " + shell_quote(path) + " >/dev/null 2>&1";
    (void)std::system(cmd.c_str());
}
}  // namespace

bool file_exists(const std::string & path) {
    std::FILE * f = std::fopen(path.c_str(), "r");
    if (!f) return false;
    std::fclose(f);
    return true;
}

long long file_size(const std::string & path) {
    std::FILE * f = std::fopen(path.c_str(), "rb");
    if (!f) return -1;
    std::fseek(f, 0, SEEK_END);
    long long s = std::ftell(f);
    std::fclose(f);
    return s;
}

bool append_text(const std::string & path, const std::string & text, long long * size_before) {
    std::FILE * f = std::fopen(path.c_str(), "ab");   // 二进制：Windows 上也写 \n，不转成 \r\n
    if (!f) { if (size_before) *size_before = -1; return false; }
    std::fseek(f, 0, SEEK_END);
    if (size_before) *size_before = std::ftell(f);
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    std::fclose(f);
    return ok;
}

bool replace_file(const std::string & src, const std::string & dst) {
    if (std::rename(src.c_str(), dst.c_str()) == 0) return true;
    std::remove(dst.c_str());
    return std::rename(src.c_str(), dst.c_str()) == 0;
}

bool read_lines(const std::string & path, std::vector<std::string> & out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(line);
    }
    return true;
}

bool remove_recent_line(const std::string & path, const std::string & line) {
    std::vector<std::string> lines;
    if (path.empty() || !read_lines(path, lines)) return false;
    const size_t stop = lines.size() > 64 ? lines.size() - 64 : 0;
    for (size_t i = lines.size(); i > stop; i--) {
        if (lines[i - 1] != line) continue;
        lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(i - 1));
        std::string text;
        for (const auto & x : lines) text += x + "\n";
        const std::string tmp = path + ".tmp";
        std::FILE * f = std::fopen(tmp.c_str(), "wb");
        if (!f) return false;
        const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
        std::fclose(f);
        if (!ok) { std::remove(tmp.c_str()); return false; }
        return replace_file(tmp, path);
    }
    return false;
}

std::string dir_of(const std::string & path) {
    const size_t p = path.find_last_of("/\\");
    return p == std::string::npos ? "." : path.substr(0, p);
}

std::string local_stamp() {
    std::time_t t = static_cast<std::time_t>(now_sec());
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y%m%d-%H%M%S", &tm);
    return buf;
}

bool archive_append(const std::string & path, const std::vector<std::string> & lines) {
    if (lines.empty() || !file_exists(dir_of(path) + "/select_corpus.enabled")) return true;
    std::string base = path;
    if (base.size() >= 4 && base.compare(base.size() - 4, 4, ".tsv") == 0) base.resize(base.size() - 4);
    const std::string ap = base + ".archive.tsv";
    std::string text;
    for (size_t i = 0; i < lines.size(); i++) {
        if (i) text += '\n';
        text += lines[i];
    }
    text += '\n';
    std::FILE * f = std::fopen(ap.c_str(), "ab");
    if (!f) return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    std::fseek(f, 0, SEEK_END);
    const long long size = std::ftell(f);
    std::fclose(f);
    if (!ok) return false;
    if (size > kRotateBytes) {
        const std::string rot = base + ".archive-" + local_stamp() + ".tsv";
        if (std::rename(ap.c_str(), rot.c_str()) == 0) try_gzip(rot);
    }
    return true;
}

std::string archive_rotate(const std::string & path) {
    // 扩展名：最后一个 . 之后全是字母数字
    std::string base = path, ext;
    const size_t dot = path.find_last_of('.');
    if (dot != std::string::npos && dot + 1 < path.size()) {
        bool alnum = true;
        for (size_t i = dot + 1; i < path.size(); i++) {
            const unsigned char c = static_cast<unsigned char>(path[i]);
            if (!std::isalnum(c)) { alnum = false; break; }
        }
        if (alnum) { base = path.substr(0, dot); ext = path.substr(dot); }
    }
    const std::string rot = base + ".part-" + local_stamp() + ext;
    if (std::rename(path.c_str(), rot.c_str()) != 0) return "";
    try_gzip(rot);
    return rot;
}

}  // namespace suzu::logic
