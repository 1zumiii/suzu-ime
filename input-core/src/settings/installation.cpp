#include "settings/installation.h"

#include <array>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <vector>

#include "sync/userdb_sync.h"

namespace suzu::input::settings {

namespace fs = std::filesystem;

namespace {

std::string read_file(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::string new_id() {                          // UUID v4
    std::random_device rd;
    std::array<unsigned char, 16> b{};
    for (auto & x : b) x = static_cast<unsigned char>(rd());
    b[6] = static_cast<unsigned char>((b[6] & 0x0f) | 0x40);
    b[8] = static_cast<unsigned char>((b[8] & 0x3f) | 0x80);
    std::string s;
    for (size_t i = 0; i < b.size(); i++) {
        char hex[3];
        std::snprintf(hex, sizeof hex, "%02x", b[i]);
        if (i == 4 || i == 6 || i == 8 || i == 10) s += '-';
        s += hex;
    }
    return s;
}

std::string quoted(const std::string & s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

std::string now_text() {
    const std::time_t t = std::time(nullptr);
    char buf[64];
    std::strftime(buf, sizeof buf, "%a %b %d %H:%M:%S %Y", std::localtime(&t));
    return buf;
}

bool has_top_key(const std::string & text, const std::string & key) {
    return text.rfind(key + ":", 0) == 0 || text.find("\n" + key + ":") != std::string::npos;
}

}  // namespace

bool ensure_installation(const std::string & user_dir, const std::string & name, const std::string & code_name, const std::string & version) {
    const fs::path file = fs::u8path(user_dir) / "installation.yaml";
    const std::string id = sync::installation_id(user_dir);
    if (!id.empty() && sync::installation_value(user_dir, "distribution_code_name") == code_name &&
        sync::installation_value(user_dir, "distribution_version") == version)
        return true;

    std::vector<std::string> lines;
    if (!id.empty()) {                          // 没有 id 的文件是坏的，不留
        std::istringstream in(read_file(file));
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
        }
    }
    auto set = [&](const std::string & key, const std::string & value) {
        if (value.empty()) return;
        for (auto & l : lines) if (l.rfind(key + ":", 0) == 0) { l = key + ": " + quoted(value); return; }
        lines.push_back(key + ": " + quoted(value));
    };
    if (id.empty()) {
        set("installation_id", new_id());
        set("install_time", now_text());
        lines.push_back("backup_config_files: true");
        set("sync_dir", sync::sync_dir(user_dir));
    } else {
        set("update_time", now_text());
    }
    set("distribution_name", name);
    set("distribution_code_name", code_name);
    set("distribution_version", version);

    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        for (const auto & l : lines) out << l << '\n';
        out.close();
        if (!out) { fs::remove(tmp, ec); return false; }
    }
    fs::rename(tmp, file, ec);
    if (!ec) return true;
    std::error_code ignored;
    fs::remove(tmp, ignored);
    return false;
}

void backup_config_files(const std::string & user_dir) {
    const std::string id = sync::installation_id(user_dir);
    if (id.empty() || sync::installation_value(user_dir, "backup_config_files") == "false") return;
    std::error_code ec;
    const fs::path to = fs::u8path(sync::sync_dir(user_dir)) / fs::u8path(id);
    fs::create_directories(to, ec);
    for (fs::directory_iterator it(fs::u8path(user_dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e;
        const fs::path from = it->path();
        const std::string name = from.filename().u8string(), ext = from.extension().u8string();
        if (!it->is_regular_file(e) || (ext != ".yaml" && ext != ".txt")) continue;
        const std::string text = read_file(from);
        const fs::path copy = to / from.filename();
        if (fs::exists(copy, e) && read_file(copy) == text) continue;
        // 带 customization 的是 Rime 早年生成的方案副本，不是用户写的
        const bool custom = name.size() > 12 && name.compare(name.size() - 12, 12, ".custom.yaml") == 0;
        if (ext == ".yaml" && !custom && has_top_key(text, "customization")) continue;
        fs::copy_file(from, copy, fs::copy_options::overwrite_existing, e);
    }
}

}  // namespace suzu::input::settings
