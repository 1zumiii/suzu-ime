#include "lexicon/lexicon_sources.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>

namespace suzu {

namespace {

constexpr const char * kAddonDir = "suzu_addons";
constexpr const char * kEnabledFile = "enabled.txt";
constexpr const char * kDictSuffix = ".dict.yaml";

// 与安卓 DictCatalog.validId 相同：[a-z][a-z0-9_-]{0,39}
bool valid_id(const std::string & id) {
    if (id.empty() || id.size() > 40 || id[0] < 'a' || id[0] > 'z') return false;
    for (char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

bool is_file(const std::filesystem::path & p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}

std::string trim(const std::string & s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) b--;
    return s.substr(a, b - a);
}

}  // namespace

std::vector<std::string> lexicon_source_files(const std::string & lexicon_dir) {
    std::vector<std::string> files = {lexicon_dir + "/8105.dict.yaml", lexicon_dir + "/base.dict.yaml",
                                      lexicon_dir + "/ext.dict.yaml"};
    if (is_file(lexicon_dir + "/extra.dict.yaml")) files.push_back(lexicon_dir + "/extra.dict.yaml");

    const std::filesystem::path addons = std::filesystem::path(lexicon_dir).parent_path() / kAddonDir;
    std::set<std::string> ids;   // 排好序、去重
    const std::filesystem::path state = addons / kEnabledFile;
    if (is_file(state)) {
        std::ifstream in(state, std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            std::string id = trim(line);
            if (valid_id(id)) ids.insert(id);
        }
    } else {
        std::error_code ec;
        const std::string suffix = kDictSuffix;
        for (std::filesystem::directory_iterator it(addons, ec), end; !ec && it != end; it.increment(ec)) {
            const std::string name = it->path().filename().string();
            if (name.size() <= suffix.size() || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
                continue;
            std::string id = name.substr(0, name.size() - suffix.size());
            if (valid_id(id)) ids.insert(id);
        }
    }
    for (const std::string & id : ids) {
        const std::filesystem::path f = addons / (id + kDictSuffix);
        if (is_file(f)) files.push_back(f.string());
    }
    return files;
}

}  // namespace suzu
