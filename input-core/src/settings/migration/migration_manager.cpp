#include "settings/migration/migration_manager.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "util/json_lite.h"

namespace fs = std::filesystem;

namespace suzu::input::migration {

namespace {

fs::path path_from_utf8(const std::string & s) {
    return fs::u8path(s);
}

std::string path_to_utf8(const fs::path & p) {
    return p.u8string();
}

std::string to_lower_ascii(std::string s) {
    for (char & ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool ends_with(const std::string & s, const std::string & suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

struct MigrationItem {
    fs::path source_abs;
    fs::path target_abs;
    std::string rel_display;
    uint64_t size = 0;
    bool conflict = false;
};

struct Options {
    bool overwrite_existing = false;
};

struct ScanResult {
    std::vector<MigrationItem> items;
    uint32_t live_userdb_dirs = 0;
    uint32_t skipped_configs = 0;
};

std::string sanitize_source_id(const std::string & raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    if (out.empty() || out == "." || out == "..") return "root";
    return out;
}

void collect_userdb_txt(const fs::path & src_root,
                        const fs::path & dst_user,
                        ScanResult * out) {
    out->items.clear();
    out->live_userdb_dirs = 0;
    out->skipped_configs = 0;

    std::error_code ec;
    if (!fs::is_directory(src_root, ec)) return;

    std::set<std::string> seen_target_keys;

    auto add_txt_if_matched = [&](const fs::path & file_path, const std::string & source_id) {
        const std::string fname = path_to_utf8(file_path.filename());
        const std::string lower = to_lower_ascii(fname);
        if (!ends_with(lower, ".userdb.txt")) return;
        const std::string safe_id = sanitize_source_id(source_id);
        const std::string dedup_key = safe_id + "/" + lower;
        if (!seen_target_keys.insert(dedup_key).second) return;

        const fs::path rel = fs::relative(file_path, src_root, ec);
        const fs::path target_dir = dst_user / "sync" / ("weasel_import_" + safe_id);
        const fs::path target = target_dir / file_path.filename();
        MigrationItem item;
        item.source_abs = file_path;
        item.target_abs = target;
        item.rel_display = ec ? fname : path_to_utf8(rel);
        item.size = fs::file_size(file_path, ec);
        item.conflict = fs::exists(target, ec);
        out->items.push_back(std::move(item));
    };

    // 1. 优先扫描 sync/<installation_id>/*.userdb.txt（多台机器分别保留，不丢词频）
    const fs::path sync_root = src_root / "sync";
    if (fs::is_directory(sync_root, ec)) {
        for (const auto & sub : fs::recursive_directory_iterator(sync_root, ec)) {
            if (ec) break;
            if (!sub.is_regular_file(ec)) continue;
            const fs::path rel_sync = fs::relative(sub.path(), sync_root, ec);
            std::string src_id = "root";
            if (!ec && rel_sync.has_parent_path()) {
                auto it = rel_sync.begin();
                if (it != rel_sync.end()) {
                    src_id = path_to_utf8(*it);
                }
            }
            add_txt_if_matched(sub.path(), src_id);
        }
    }

    // 2. 再扫描源目录顶层：收集 *.userdb.txt，统计但不复制活的 *.userdb 和 *.custom.yaml
    ec.clear();
    for (const auto & entry : fs::directory_iterator(src_root, ec)) {
        if (ec) break;
        const std::string name = path_to_utf8(entry.path().filename());
        const std::string lower = to_lower_ascii(name);

        if (entry.is_directory(ec)) {
            if (ends_with(lower, ".userdb")) {
                ++out->live_userdb_dirs;
            }
            continue;
        }
        if (!entry.is_regular_file(ec)) continue;

        if (ends_with(lower, ".userdb.txt")) {
            add_txt_if_matched(entry.path(), "root");
        } else if (ends_with(lower, ".custom.yaml") || lower == "installation.yaml") {
            ++out->skipped_configs;
        }
    }

    std::sort(out->items.begin(), out->items.end(), [](const MigrationItem & a, const MigrationItem & b) {
        return a.rel_display < b.rel_display;
    });
}

bool parse_options(const std::string & options_json, Options * out) {
    if (options_json.empty()) return true;
    std::vector<std::pair<std::string, json::Value>> kv;
    std::string err;
    if (!json::parse_flat_object(options_json, &kv, &err)) {
        return false;
    }
    for (const auto & item : kv) {
        if (item.first == "overwrite_existing" && item.second.kind == json::Value::Bool) {
            out->overwrite_existing = item.second.b;
        }
    }
    return true;
}

}  // namespace

SuzuStatus preview_json(const std::string & source_dir,
                        const std::string & target_user_dir,
                        const std::string & target_models_dir,
                        std::string * out_json) {
    (void)target_models_dir;
    if (!out_json || source_dir.empty() || target_user_dir.empty()) {
        return SUZU_E_INVALID_ARGUMENT;
    }

    const fs::path src = path_from_utf8(source_dir);
    std::error_code ec;
    if (!fs::is_directory(src, ec)) {
        return SUZU_E_NOT_FOUND;
    }

    ScanResult scan;
    collect_userdb_txt(src, path_from_utf8(target_user_dir), &scan);

    uint32_t conflict_count = 0;
    uint64_t total_bytes = 0;
    for (const auto & it : scan.items) {
        total_bytes += it.size;
        if (it.conflict) ++conflict_count;
    }

    const bool needs_sync_export = scan.items.empty() && scan.live_userdb_dirs > 0;

    std::ostringstream oss;
    oss << "{"
        << "\"source_dir\":" << json::quote(source_dir)
        << ",\"source_readonly\":true"
        << ",\"total_files\":" << scan.items.size()
        << ",\"total_bytes\":" << total_bytes
        << ",\"user_dict_files\":" << scan.items.size()
        << ",\"custom_config_files\":0"
        << ",\"model_files\":0"
        << ",\"conflict_files\":" << conflict_count
        << ",\"live_userdb_dirs\":" << scan.live_userdb_dirs
        << ",\"skipped_configs\":" << scan.skipped_configs
        << ",\"needs_sync_export\":" << (needs_sync_export ? "true" : "false")
        << ",\"items\":[";

    const size_t cap = std::min<size_t>(scan.items.size(), 200);
    for (size_t i = 0; i < cap; ++i) {
        if (i > 0) oss << ",";
        const auto & it = scan.items[i];
        oss << "{"
            << "\"category\":\"user_dict\""
            << ",\"relative_path\":" << json::quote(it.rel_display)
            << ",\"size\":" << it.size
            << ",\"conflict\":" << (it.conflict ? "true" : "false")
            << "}";
    }
    oss << "]}";
    *out_json = oss.str();
    return SUZU_OK;
}

SuzuStatus execute_json(const std::string & source_dir,
                        const std::string & target_user_dir,
                        const std::string & target_models_dir,
                        const std::string & staging_dir,
                        const std::string & options_json,
                        std::string * out_result_json) {
    (void)target_models_dir;
    if (!out_result_json || source_dir.empty() || target_user_dir.empty() || staging_dir.empty()) {
        return SUZU_E_INVALID_ARGUMENT;
    }

    Options opts;
    if (!parse_options(options_json, &opts)) {
        *out_result_json = "{\"error\":\"迁移选项 JSON 格式无效\"}";
        return SUZU_E_VALIDATION;
    }

    const fs::path src = path_from_utf8(source_dir);
    std::error_code ec;
    if (!fs::is_directory(src, ec)) {
        *out_result_json = "{\"error\":\"源目录不存在或不可访问\"}";
        return SUZU_E_NOT_FOUND;
    }

    const fs::path dst_user = path_from_utf8(target_user_dir);
    const fs::path stage_root = path_from_utf8(staging_dir);

    if (fs::weakly_canonical(src, ec) == fs::weakly_canonical(dst_user, ec)) {
        *out_result_json = "{\"error\":\"源目录与 Suzu 目标目录相同，已取消迁移\"}";
        return SUZU_E_VALIDATION;
    }

    ScanResult scan;
    collect_userdb_txt(src, dst_user, &scan);

    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    const std::string batch_id = "migration-" + std::to_string(now_ms);
    const fs::path batch_dir = stage_root / batch_id;
    const fs::path copy_dir = batch_dir / "copy";
    const fs::path backup_dir = batch_dir / "backup";
    fs::create_directories(copy_dir, ec);
    fs::create_directories(backup_dir, ec);
    if (ec) {
        *out_result_json = "{\"error\":\"无法创建迁移暂存目录\"}";
        return SUZU_E_IO;
    }

    struct PlannedCopy {
        MigrationItem item;
        fs::path staged_file;
        fs::path backup_file;
        bool had_original = false;
    };

    std::vector<PlannedCopy> plan;
    uint32_t skipped_count = 0;

    // 阶段 1：只读复制 *.userdb.txt 快照到暂存区（不动源目录、不动目标目录）
    for (size_t idx = 0; idx < scan.items.size(); ++idx) {
        const auto & it = scan.items[idx];
        if (it.conflict && !opts.overwrite_existing) {
            ++skipped_count;
            continue;
        }

        PlannedCopy pc;
        pc.item = it;
        pc.staged_file = copy_dir / (std::to_string(idx) + ".txt");
        pc.backup_file = backup_dir / (std::to_string(idx) + ".bak");
        pc.had_original = fs::exists(it.target_abs, ec);

        if (!fs::copy_file(it.source_abs, pc.staged_file, fs::copy_options::overwrite_existing, ec)) {
            fs::remove_all(batch_dir, ec);
            *out_result_json = "{\"error\":\"复制用户词频快照到暂存区失败，未修改任何目标文件\"}";
            return SUZU_E_IO;
        }
        plan.push_back(std::move(pc));
    }

    // 阶段 2：提交到 sync/weasel_import/，失败时严格回滚
    std::vector<PlannedCopy *> applied;
    bool commit_ok = true;
    std::string fail_reason;

    for (auto & pc : plan) {
        fs::create_directories(pc.item.target_abs.parent_path(), ec);
        if (ec) {
            commit_ok = false;
            fail_reason = "无法创建同步导入目录";
            break;
        }
        if (pc.had_original) {
            fs::copy_file(pc.item.target_abs, pc.backup_file, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                commit_ok = false;
                fail_reason = "备份已有快照失败";
                break;
            }
        }
        fs::copy_file(pc.staged_file, pc.item.target_abs, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            commit_ok = false;
            fail_reason = "写入同步导入目录失败";
            break;
        }
        applied.push_back(&pc);
    }

    if (!commit_ok) {
        for (auto it = applied.rbegin(); it != applied.rend(); ++it) {
            PlannedCopy * pc = *it;
            std::error_code rec;
            if (pc->had_original) {
                fs::copy_file(pc->backup_file, pc->item.target_abs, fs::copy_options::overwrite_existing, rec);
            } else {
                fs::remove(pc->item.target_abs, rec);
            }
        }
        fs::remove_all(batch_dir, ec);
        std::ostringstream err_oss;
        err_oss << "{\"error\":" << json::quote(fail_reason) << ",\"rolled_back\":true}";
        *out_result_json = err_oss.str();
        return SUZU_E_IO;
    }

    uint64_t copied_bytes = 0;
    for (const auto & pc : plan) {
        copied_bytes += pc.item.size;
    }
    fs::remove_all(batch_dir, ec);

    std::ostringstream oss;
    oss << "{"
        << "\"batch_id\":" << json::quote(batch_id)
        << ",\"copied_files\":" << plan.size()
        << ",\"skipped_files\":" << skipped_count
        << ",\"custom_config_files\":0"
        << ",\"copied_bytes\":" << copied_bytes
        << ",\"sync_dir\":" << json::quote(path_to_utf8(dst_user / "sync"))
        << ",\"source_untouched\":true"
        << "}";
    *out_result_json = oss.str();
    return SUZU_OK;
}

}  // namespace suzu::input::migration
