#include "dicts/dict_pack.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>

#include "dicts/user_dicts.h"
#include "util/json_lite.h"

namespace suzu::input::dict_pack {
namespace {

namespace fs = std::filesystem;

constexpr const char * kLock = "dict_pack.lock";
constexpr const char * kPatch = "suzu_pack.yaml";
constexpr const char * kPackMain = "pack.main.yaml";
constexpr const char * kPackLock = "pack.lock";
constexpr const char * kDirPrefix = "cn_dicts_";
constexpr size_t kMaxText = 4u << 20;

fs::path P(const std::string & s) { return fs::u8path(s); }

bool read_text(const fs::path & p, std::string * out) {
    std::error_code ec;
    auto sz = fs::file_size(p, ec);
    if (ec || sz > kMaxText) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    out->assign((size_t)sz, '\0');
    in.read(out->data(), (std::streamsize)sz);
    return (size_t)in.gcount() == (size_t)sz;
}

bool write_atomic(const fs::path & p, const std::string & text) {
    std::error_code ec;
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        out.flush();
        if (!out) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, p, ec);
    if (ec) fs::remove(tmp, ec);
    return !ec;
}

// 锁文件：每行“键<Tab>值”
std::map<std::string, std::string> read_lock(const fs::path & p) {
    std::map<std::string, std::string> kv;
    std::string text;
    if (!read_text(p, &text)) return kv;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto tab = line.find('\t');
        if (tab == std::string::npos || tab == 0) continue;
        std::string v = line.substr(tab + 1);
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
        kv[line.substr(0, tab)] = v;
    }
    return kv;
}

bool valid_pack(const std::string & s) { return std::regex_match(s, std::regex("[a-z][a-z0-9_-]{0,39}")); }
bool valid_commit(const std::string & s) { return std::regex_match(s, std::regex("[0-9a-f]{40}")); }

std::string error_json(const std::string & why) { return "{\"error\":" + json::quote(why) + "}"; }

std::string main_dict_file() { return dicts::main_dict() + ".dict.yaml"; }

// 用户目录里是不是装着下载版本：锁文件带 bundled（只有 install 会写）
bool has_download(const std::map<std::string, std::string> & lock) {
    auto it = lock.find("bundled");
    auto pk = lock.find("pack");
    return it != lock.end() && pk != lock.end() && valid_pack(pk->second);
}

void remove_download(const fs::path & user, const std::string & pack) {
    std::error_code ec;
    for (const char * f : {kLock, kPatch}) fs::remove(user / f, ec);
    fs::remove(user / P(main_dict_file()), ec);
    fs::remove_all(user / P(kDirPrefix + pack), ec);
    fs::remove_all(user / P(kDirPrefix + pack + "_cell"), ec);
}

// 把 dir 换成 src：旧目录先改名备份，换入失败就恢复
bool swap_dir(const fs::path & src, const fs::path & dst) {
    std::error_code ec;
    fs::path backup = dst.parent_path() / P("." + dst.filename().u8string() + ".old");
    fs::remove_all(backup, ec);
    const bool had = fs::exists(dst, ec);
    if (had) {
        fs::rename(dst, backup, ec);
        if (ec) return false;
    }
    fs::rename(src, dst, ec);
    if (ec) {
        // 暂存目录和用户目录不在同一个卷上时改名会失败，改为复制
        std::error_code copy_ec;
        fs::copy(src, dst, fs::copy_options::recursive, copy_ec);
        if (copy_ec) {
            fs::remove_all(dst, ec);
            if (had) fs::rename(backup, dst, ec);
            return false;
        }
    }
    fs::remove_all(backup, ec);
    return true;
}

}  // namespace

SuzuStatus status(const std::string & user_dir, const std::string & shared_dir, std::string * out_json) {
    const auto bundled = read_lock(P(shared_dir) / kLock);
    const auto user = read_lock(P(user_dir) / kLock);
    const bool downloaded = has_download(user);
    const auto & active = downloaded ? user : bundled;
    auto get = [](const std::map<std::string, std::string> & m, const char * k) {
        auto it = m.find(k);
        return it == m.end() ? std::string() : it->second;
    };
    *out_json = "{\"pack\":" + json::quote(get(active, "pack")) + ",\"commit\":" + json::quote(get(active, "commit")) +
                ",\"bundled_commit\":" + json::quote(get(bundled, "commit")) +
                ",\"downloaded\":" + (downloaded ? "true" : "false") + "}";
    return SUZU_OK;
}

SuzuStatus install(const std::string & user_dir, const std::string & shared_dir, const std::string & staging_dir,
                   std::string * out_json) {
    std::error_code ec;
    const fs::path user = P(user_dir), staging = P(staging_dir);
    // 包里只能有 cn_dicts_<包名>/ 和 cn_dicts_<包名>_cell/
    std::string pack;
    for (const auto & e : fs::directory_iterator(staging, ec)) {
        const std::string name = e.path().filename().u8string();
        if (name.rfind(kDirPrefix, 0) == 0 && e.is_directory() && fs::is_regular_file(e.path() / kPackMain)) {
            if (!pack.empty()) { *out_json = error_json("pack_content_mismatch"); return SUZU_E_VALIDATION; }
            pack = name.substr(std::string(kDirPrefix).size());
        }
    }
    if (ec || pack.empty() || !valid_pack(pack)) { *out_json = error_json("pack_missing_files"); return SUZU_E_VALIDATION; }
    const std::string dir = kDirPrefix + pack, cell = dir + "_cell";
    for (const auto & e : fs::directory_iterator(staging, ec)) {
        const std::string name = e.path().filename().u8string();
        if (name == "__MACOSX" || name == ".DS_Store") continue;
        if ((name != dir && name != cell) || !e.is_directory()) { *out_json = error_json("pack_content_mismatch"); return SUZU_E_VALIDATION; }
    }
    auto lock = read_lock(staging / P(dir) / kPackLock);
    if (lock["pack"] != pack || !valid_commit(lock["commit"])) { *out_json = error_json("pack_content_mismatch"); return SUZU_E_VALIDATION; }
    const auto bundled = read_lock(P(shared_dir) / kLock);
    auto bundled_pack = bundled.find("pack");
    if (bundled_pack == bundled.end() || bundled_pack->second != pack) { *out_json = error_json("pack_not_bundled"); return SUZU_E_VALIDATION; }

    // 主词典：包里的 pack.main.yaml 改名成方案用的主词典，导入路径已经是 cn_dicts_<包名>/
    std::string main_text;
    if (!read_text(staging / P(dir) / kPackMain, &main_text) || main_text.find("import_tables:") == std::string::npos ||
        !fs::is_regular_file(staging / P(dir) / "base.dict.yaml")) {
        *out_json = error_json("pack_missing_files");
        return SUZU_E_VALIDATION;
    }
    {
        std::istringstream in(main_text);
        std::string line, out;
        bool renamed = false;
        while (std::getline(in, line)) {
            if (!renamed && line.rfind("name:", 0) == 0) {
                line = "name: " + dicts::main_dict();
                renamed = true;
            }
            out += line + "\n";
        }
        if (!renamed) { *out_json = error_json("pack_missing_files"); return SUZU_E_VALIDATION; }
        main_text = out;
    }
    // 补丁：沿用内置包的方案显示名，AI 候选生成改读下载的目录
    std::string label;
    {
        std::string patch;
        std::smatch m;
        if (read_text(P(shared_dir) / kPatch, &patch) &&
            std::regex_search(patch, m, std::regex("schema/name:[ \\t]*([^\\r\\n]+)")))
            label = m[1].str();
    }
    std::string patch = "patch:\n";
    if (!label.empty()) patch += "  schema/name: " + label + "\n";
    patch += "  llm_rerank/lexicon_dir: " + dir + "\n";
    std::string lock_text;
    for (const auto & [k, v] : lock)
        if (k != "bundled") lock_text += k + "\t" + v + "\n";
    lock_text += "bundled\t" + (bundled.count("commit") ? bundled.at("commit") : std::string()) + "\n";

    fs::create_directories(user, ec);
    // 先换词库目录，再写主词典和补丁；任何一步失败都回到内置词库，不留一半
    const auto old_lock = read_lock(user / kLock);
    if (has_download(old_lock) && old_lock.at("pack") != pack) remove_download(user, old_lock.at("pack"));
    bool ok = swap_dir(staging / P(dir), user / P(dir));
    if (ok) {
        if (fs::is_directory(staging / P(cell))) ok = swap_dir(staging / P(cell), user / P(cell));
        else fs::remove_all(user / P(cell), ec);
    }
    ok = ok && write_atomic(user / P(main_dict_file()), main_text) && write_atomic(user / kPatch, patch) &&
         write_atomic(user / kLock, lock_text);
    if (!ok) {
        remove_download(user, pack);
        *out_json = error_json("write_failed");
        return SUZU_E_IO;
    }
    // 主词库变了：附加和外部词库按新主词库重新去重、合并，随后的部署装上新的一份
    std::string err;
    dicts::compose(user_dir, shared_dir, &err);
    return status(user_dir, shared_dir, out_json);
}

bool reconcile(const std::string & user_dir, const std::string & shared_dir) {
    const fs::path user = P(user_dir);
    const auto lock = read_lock(user / kLock);
    if (!has_download(lock)) return false;
    const auto bundled = read_lock(P(shared_dir) / kLock);
    auto bc = bundled.find("commit");
    if (bc == bundled.end() || !valid_commit(bc->second)) return false;   // 读不到内置版本时不动
    auto bp = bundled.find("pack");
    const bool same_pack = bp != bundled.end() && bp->second == lock.at("pack");
    // 内置的换过版本（升级装了新词库），或者和下载的同一版：下载版本不再有用
    if (same_pack && lock.at("bundled") == bc->second && lock.count("commit") && lock.at("commit") != bc->second)
        return false;
    remove_download(user, lock.at("pack"));
    std::string err;
    dicts::compose(user_dir, shared_dir, &err);
    return true;
}

}  // namespace suzu::input::dict_pack
