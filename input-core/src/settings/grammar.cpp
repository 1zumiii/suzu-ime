#include "settings/grammar.h"

#include <filesystem>
#include <fstream>
#include <system_error>

namespace suzu::input::settings {

namespace {

namespace fs = std::filesystem;

bool has_grammar(const std::string & dir) {
    if (dir.empty()) return false;
    std::error_code ec;
    const fs::path p = fs::u8path(dir) / kGrammarFile;
    return fs::is_regular_file(p, ec) && fs::file_size(p, ec) > 0 && !ec;
}

bool is_auto_patch(const fs::path & patch) {
    std::ifstream in(patch, std::ios::binary);
    std::string first;
    if (!in || !std::getline(in, first)) return false;
    if (!first.empty() && first.back() == '\r') first.pop_back();
    return first == kGrammarAutoMarker;
}

}  // namespace

bool sync_grammar_patch(const std::string & user_data_dir, const std::string & shared_data_dir) {
    if (user_data_dir.empty()) return false;
    std::error_code ec;
    const fs::path patch = fs::u8path(user_data_dir) / kGrammarPatchFile;
    const bool exists = fs::exists(patch, ec);
    if (has_grammar(user_data_dir) || has_grammar(shared_data_dir)) {
        if (!exists || !is_auto_patch(patch)) return false;
        return fs::remove(patch, ec);
    }
    if (exists) return false;   // 用户已手动停用，或已写过自动补丁
    // 内容与设置页停用时写的补丁相同（GrammarSwitch.cs、Android SuzuAssets.kt）
    std::ofstream out(patch, std::ios::binary | std::ios::trunc);
    out << kGrammarAutoMarker << "\n"
        << "patch:\n"
        << "  grammar/language: \"\"\n"
        << "  translator/contextual_suggestions: false\n"
        << "  model_badge_filter/badge: \"\"\n";
    return static_cast<bool>(out);
}

}  // namespace suzu::input::settings
