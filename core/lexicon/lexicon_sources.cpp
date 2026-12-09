#include "lexicon/lexicon_sources.h"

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

bool path_exists(const std::filesystem::path & p) {
    std::error_code ec;
    return std::filesystem::exists(p, ec);
}

std::string trim(const std::string & s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) b--;
    return s.substr(a, b - a);
}

std::filesystem::path user_root(const std::string & lexicon_dir, const std::string & user_dir) {
    if (!user_dir.empty()) return std::filesystem::u8path(user_dir);
    return std::filesystem::u8path(lexicon_dir).parent_path();
}

}  // namespace

std::string active_user_dict_pack(const std::string & user_dir) {
    if (user_dir.empty()) return "";
    std::ifstream in(std::filesystem::u8path(user_dir) / "suzu_dicts" / "active.txt", std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.rfind("pack=", 0) != 0) continue;
        std::string pack = line.substr(5);
        // 合并词库名由核心生成（suzu_ud_<代号>），这里仍按 id 规则核对，防止路径穿越
        return valid_id(pack) ? pack : "";
    }
    return "";
}

LexiconSources lexicon_sources(const std::string & lexicon_dir, const std::string & user_dir) {
    LexiconSources out;
    std::vector<std::string> & files = out.files;
    files = {lexicon_dir + "/8105.dict.yaml", lexicon_dir + "/base.dict.yaml", lexicon_dir + "/ext.dict.yaml"};
    if (is_file(lexicon_dir + "/extra.dict.yaml")) files.push_back(lexicon_dir + "/extra.dict.yaml");

    const std::filesystem::path root = user_root(lexicon_dir, user_dir);
    const std::filesystem::path addons = root / kAddonDir;
    std::set<std::string> ids;   // 排好序、去重
    const std::filesystem::path state = addons / kEnabledFile;
    if (path_exists(state)) {
        std::ifstream in(state, std::ios::binary);
        if (!is_file(state) || !in) {
            out.addon_list = AddonListState::Unreadable;
        } else {
            out.addon_list = AddonListState::Read;
            std::string line;
            while (std::getline(in, line)) {
                std::string id = trim(line);
                if (valid_id(id)) ids.insert(id);
            }
            if (in.bad()) {
                out.addon_list = AddonListState::Unreadable;
                ids.clear();
            }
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
    if (!user_dir.empty()) {
        const std::string pack = active_user_dict_pack(user_dir);
        if (!pack.empty()) {
            const std::filesystem::path f = root / (pack + kDictSuffix);
            if (is_file(f)) files.push_back(f.string());
        }
    }
    return out;
}

std::vector<std::string> lexicon_source_files(const std::string & lexicon_dir, const std::string & user_dir) {
    return lexicon_sources(lexicon_dir, user_dir).files;
}

}  // namespace suzu
