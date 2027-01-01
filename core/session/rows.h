// 逐行读制表符分隔的文件（词典、短语表）
#pragma once
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace suzu::session {

// 逐行给出各列。yaml：词条在 ... 之后
template <class F>
void each_row(const std::string & path, bool yaml, F && f) {
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    bool body = !yaml;
    std::vector<std::string_view> col;
    for (std::string l; std::getline(in, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (!body) { body = l.compare(0, 3, "...") == 0; continue; }
        if (l.empty() || l[0] == '#') continue;
        col.clear();
        for (size_t p = 0; p <= l.size();) {
            const size_t e = std::min(l.find('\t', p), l.size());
            col.push_back(std::string_view(l).substr(p, e - p));
            p = e + 1;
        }
        f(col);
    }
}

}  // namespace suzu::session
