// 读旧引擎的用户词库。只有这个文件包含 Rime 的 C++ 头文件。
#include <cstdint>
#include <filesystem>
#include <memory>

#include "hollow/legacy_words.h"

#include <rime/dict/db.h>
#include <rime/dict/user_db.h>

namespace suzu::input::hollow {

namespace fs = std::filesystem;

std::optional<LegacyWords> read_legacy(const std::string & user_dir, const std::string & name, const std::string & prefix) {
    std::error_code ec;
    const fs::path from = fs::u8path(user_dir) / fs::u8path(name + ".userdb");
    // LevelDB 打开时会改写目录里的文件，所以只打开副本
    const std::string copy_name = "suzu/import/" + name;
    const fs::path dir = fs::u8path(user_dir) / "suzu" / "import", to = dir / fs::u8path(name + ".userdb");
    fs::remove_all(to, ec);
    fs::create_directories(to, ec);
    for (const auto & e : fs::directory_iterator(from, ec)) {
        if (!e.is_regular_file(ec) || e.path().filename() == "LOCK") continue;
        fs::copy_file(e.path(), to / e.path().filename(), fs::copy_options::overwrite_existing, ec);
        if (ec) break;
    }
    std::optional<LegacyWords> out;
    if (!ec) try {
        auto * component = rime::UserDb::Require("userdb");
        std::unique_ptr<rime::Db> db(component ? component->Create(copy_name) : nullptr);
        if (db && db->Open()) {
            LegacyWords w;
            std::string tick, key, value;
            if (db->MetaFetch("/tick", &tick)) w.tick = std::strtoull(tick.c_str(), nullptr, 10);
            if (auto all = db->QueryAll()) {
                while (all->GetNextRecord(&key, &value)) {
                    if (key.empty() || key[0] == '\x01') continue;
                    rime::UserDbValue v;
                    std::optional<suzu::input::UserWords::Entry> e;
                    if (v.Unpack(value)) e = from_legacy(key, v.commits, v.dee, v.tick, prefix);
                    if (e) w.entries.push_back(std::move(*e));
                    else w.skipped++;
                }
            }
            out = std::move(w);
            db->Close();
        }
    } catch (...) {
        out.reset();
    }
    std::error_code ignored;
    fs::remove_all(to, ignored);
    fs::remove(dir, ignored);
    return out;
}

}  // namespace suzu::input::hollow
