#include "session/flat_config.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

namespace suzu::session {

FlatConfig FlatConfig::parse(std::string text) {
    FlatConfig c;
    c.text_ = std::move(text);
    c.text_.shrink_to_fit();
    const std::string_view t = c.text_;
    for (size_t p = 0; p < t.size();) {
        const size_t e = std::min(t.find('\n', p), t.size());
        const size_t n = e > p && t[e - 1] == '\r' ? e - p - 1 : e - p;
        const std::string_view line = t.substr(p, n);
        size_t eq = line.find('=');
        if (eq != std::string_view::npos && eq && line[eq - 1] == '/')          // 键名本身是“=”（标点表）
            if (const size_t next = line.find('=', eq + 1); next != std::string_view::npos) eq = next;
        if (eq != std::string_view::npos && eq > 0)
            c.lines_.push_back({static_cast<uint32_t>(p), static_cast<uint32_t>(eq), static_cast<uint32_t>(n)});
        p = e + 1;
    }
    std::sort(c.lines_.begin(), c.lines_.end(), [&](const Line & x, const Line & y) {
        const int k = c.path(x).compare(c.path(y));
        return k ? k < 0 : x.at < y.at;
    });
    // 同一路径写了几次时只认第一次
    c.lines_.erase(std::unique(c.lines_.begin(), c.lines_.end(), [&](const Line & x, const Line & y) { return c.path(x) == c.path(y); }),
                   c.lines_.end());
    c.lines_.shrink_to_fit();
    return c;
}

std::optional<std::string> FlatConfig::value(std::string_view key) const {
    const auto it = std::lower_bound(lines_.begin(), lines_.end(), key, [&](const Line & l, std::string_view k) { return path(l) < k; });
    if (it == lines_.end() || path(*it) != key) return std::nullopt;
    return text_.substr(it->at + it->path + 1u, it->size - it->path - 1u);
}

std::vector<std::string_view> FlatConfig::children(const std::string & key) const {
    const std::string prefix = key.empty() ? key : key + "/";
    std::vector<std::pair<uint32_t, std::string_view>> found;
    for (auto it = std::lower_bound(lines_.begin(), lines_.end(), prefix, [&](const Line & l, const std::string & k) { return path(l) < k; });
         it != lines_.end() && path(*it).substr(0, prefix.size()) == prefix; ++it) {
        const std::string_view rest = path(*it).substr(prefix.size());
        const std::string_view name = rest.substr(0, rest.find('/'));
        if (!found.empty() && found.back().second == name) found.back().first = std::min(found.back().first, it->at);
        else found.push_back({it->at, name});
    }
    std::sort(found.begin(), found.end());
    std::vector<std::string_view> out;
    for (const auto & f : found)                // “a”与“a/b”之间可能隔着“a-b”，同名的不一定相邻
        if (std::find(out.begin(), out.end(), f.second) == out.end()) out.push_back(f.second);
    return out;
}

std::optional<FlatConfig> FlatConfig::load(const std::string & path) {
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (!in) return std::nullopt;
    return parse(std::string(std::istreambuf_iterator<char>(in), {}));
}

std::optional<std::string> FlatConfig::get_string(const std::string & key) const {
    return value(key);
}
std::optional<bool> FlatConfig::get_bool(const std::string & key) const {
    const auto v = get_string(key);
    if (v == "true") return true;
    if (v == "false") return false;
    return std::nullopt;
}
std::optional<double> FlatConfig::get_double(const std::string & key) const {
    const auto v = get_string(key);
    if (!v || v->empty()) return std::nullopt;
    char * end = nullptr;
    const double d = std::strtod(v->c_str(), &end);
    return *end ? std::nullopt : std::optional<double>(d);
}
std::optional<int> FlatConfig::get_int(const std::string & key) const {
    const auto v = get_string(key);
    if (!v || v->empty()) return std::nullopt;
    char * end = nullptr;
    const long n = std::strtol(v->c_str(), &end, 0);
    return *end ? std::nullopt : std::optional<int>(static_cast<int>(n));
}
std::vector<std::string> FlatConfig::get_list(const std::string & key) const {
    std::vector<std::string> out;
    for (const auto n : children(key))
        if (n.substr(0, 1) == "@")
            if (auto v = value(key + "/" + std::string(n))) out.push_back(std::move(*v));
    return out;
}
std::vector<std::string> FlatConfig::list_paths(const std::string & key) const {
    std::vector<std::string> out;
    for (const auto n : children(key)) if (n.substr(0, 1) == "@") out.push_back(key + "/" + std::string(n));
    return out;
}
std::vector<std::string> FlatConfig::get_keys(const std::string & key) const {
    const auto v = children(key);
    if (v.empty() || v[0].substr(0, 1) == "@") return {};
    return {v.begin(), v.end()};
}

}  // namespace suzu::session
