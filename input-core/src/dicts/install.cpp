#include "dicts/install.h"

#include <filesystem>
#include <fstream>

#include "dicts/user_dicts.h"

namespace suzu::input::dicts {

namespace {

namespace fs = std::filesystem;

fs::path full_check_marker(const std::string & user_dir) {
    return fs::u8path(user_dir) / "suzu_dicts" / "full_check.txt";
}

}  // namespace

void mark_full_check(const std::string & user_dir, const std::string & why) {
    std::ofstream(full_check_marker(user_dir), std::ios::binary | std::ios::trunc) << why << "\n";
}

bool consume_full_check(const std::string & user_dir) {
    std::error_code ec;
    return fs::remove(full_check_marker(user_dir), ec);
}

bool prepare(const std::string & user_dir) {
    recover(user_dir);
    const bool installed = install_next(user_dir, nullptr);
    const bool forced = consume_full_check(user_dir);
    return installed || forced;
}

}  // namespace suzu::input::dicts
