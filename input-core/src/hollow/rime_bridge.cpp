#include "hollow/rime_bridge.h"

#include <cstdint>
#include <filesystem>
#include <memory>

#include "hollow/legacy_words.h"

#include <rime_api.h>
#include <rime/config.h>
#include <rime/dict/db.h>
#include <rime/dict/user_db.h>

namespace suzu::input::hollow {

namespace fs = std::filesystem;

namespace {

void flatten(const rime::an<rime::ConfigItem> & item, const std::string & path, std::string & out) {
    if (!item) return;
    if (auto map = rime::As<rime::ConfigMap>(item)) {
        for (auto it = map->begin(); it != map->end(); ++it) {
            // “/”在路径里是分隔符，标点表的这个键写成 slash（见 core/session/read_options.cpp）
            const std::string key = it->first == "/" ? "slash" : it->first;
            flatten(it->second, path.empty() ? key : path + "/" + key, out);
        }
    } else if (auto list = rime::As<rime::ConfigList>(item)) {
        for (size_t i = 0; i < list->size(); i++) flatten(list->GetAt(i), path + "/@" + std::to_string(i), out);
    } else if (auto value = rime::As<rime::ConfigValue>(item)) {
        out += path + "=";
        for (char c : value->str()) out += c == '\n' || c == '\r' ? ' ' : c;
        out += "\n";
    }
}

}  // namespace

std::optional<std::string> flatten_config(const std::string & config_id) {
    RimeApi * api = rime_get_api();
    RimeConfig cfg{};
    if (!api || !api->config_open(config_id.c_str(), &cfg)) return std::nullopt;
    std::string out;
    try {
        if (auto * c = static_cast<rime::Config *>(cfg.ptr)) flatten(c->GetItem(""), "", out);
    } catch (...) {
        out.clear();
    }
    api->config_close(&cfg);
    if (out.empty()) return std::nullopt;
    return out;
}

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

std::vector<std::pair<std::string, bool>> read_kept_options(const std::vector<std::string> & names) {
    std::vector<std::pair<std::string, bool>> out;
    RimeApi * api = rime_get_api();
    RimeConfig cfg{};
    if (!api || !RIME_API_AVAILABLE(api, user_config_open) || !api->user_config_open("user", &cfg)) return out;
    for (const auto & name : names) {
        Bool on = False;
        if (api->config_get_bool(&cfg, ("var/option/" + name).c_str(), &on)) out.push_back({name, on != False});
    }
    api->config_close(&cfg);
    return out;
}

}  // namespace suzu::input::hollow
