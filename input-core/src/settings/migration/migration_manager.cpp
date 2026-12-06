#include "settings/migration/migration_manager.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <filesystem>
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

enum class Category {
    UserDict,
    CustomConfig,
    Model,
};

struct MigrationItem {
    Category category;
    fs::path source_abs;
    fs::path target_abs;
    std::string rel_display;
    uint64_t size = 0;
    bool conflict = false;
};

struct Options {
    bool include_user_dicts = true;
    bool include_custom_configs = true;
    bool include_models = true;
    bool overwrite_existing = false;
};

bool is_host_specific_config(const std::string & lower_name) {
    return lower_name == "weasel.custom.yaml" ||
           lower_name == "squirrel.custom.yaml" ||
           lower_name == "installation.yaml" ||
           lower_name == "user.yaml";
}

void collect_items(const fs::path & src_root,
                   const fs::path & dst_user,
                   const fs::path & dst_models,
                   std::vector<MigrationItem> * items,
                   uint32_t * skipped_host_configs) {
    items->clear();
    if (skipped_host_configs) *skipped_host_configs = 0;

    std::error_code ec;
    if (!fs::is_directory(src_root, ec)) return;

    for (const auto & entry : fs::directory_iterator(src_root, ec)) {
        if (ec) break;
        const std::string name = path_to_utf8(entry.path().filename());
        const std::string lower = to_lower_ascii(name);

        if (entry.is_directory(ec)) {
            if (ends_with(lower, ".userdb")) {
                // 遍历 *.userdb 内部所有文件
                for (const auto & sub : fs::recursive_directory_iterator(entry.path(), ec)) {
                    if (ec) break;
                    if (!sub.is_regular_file(ec)) continue;
                    const fs::path rel = fs::relative(sub.path(), src_root, ec);
                    if (ec) continue;
                    const fs::path target = dst_user / rel;
                    MigrationItem item;
                    item.category = Category::UserDict;
                    item.source_abs = sub.path();
                    item.target_abs = target;
                    item.rel_display = path_to_utf8(rel);
                    item.size = fs::file_size(sub.path(), ec);
                    item.conflict = fs::exists(target, ec);
                    items->push_back(std::move(item));
                }
            }
            continue;
        }

        if (!entry.is_regular_file(ec)) continue;

        if (is_host_specific_config(lower)) {
            if (skipped_host_configs) ++(*skipped_host_configs);
            continue;
        }

        if (ends_with(lower, ".custom.yaml") || lower == "suzu_settings.yaml") {
            const fs::path target = dst_user / entry.path().filename();
            MigrationItem item;
            item.category = Category::CustomConfig;
            item.source_abs = entry.path();
            item.target_abs = target;
            item.rel_display = name;
            item.size = fs::file_size(entry.path(), ec);
            item.conflict = fs::exists(target, ec);
            items->push_back(std::move(item));
        } else if (ends_with(lower, ".userdb.txt") || ends_with(lower, ".dict.yaml")) {
            const fs::path target = dst_user / entry.path().filename();
            MigrationItem item;
            item.category = Category::UserDict;
            item.source_abs = entry.path();
            item.target_abs = target;
            item.rel_display = name;
            item.size = fs::file_size(entry.path(), ec);
            item.conflict = fs::exists(target, ec);
            items->push_back(std::move(item));
        } else if (ends_with(lower, ".gguf") || ends_with(lower, ".gram") ||
                   (lower.find("vocab") != std::string::npos && ends_with(lower, ".txt"))) {
            const fs::path target = dst_models / entry.path().filename();
            MigrationItem item;
            item.category = Category::Model;
            item.source_abs = entry.path();
            item.target_abs = target;
            item.rel_display = name;
            item.size = fs::file_size(entry.path(), ec);
            item.conflict = fs::exists(target, ec);
            items->push_back(std::move(item));
        }
    }

    std::sort(items->begin(), items->end(), [](const MigrationItem & a, const MigrationItem & b) {
        return a.rel_display < b.rel_display;
    });
}

const char * category_name(Category c) {
    switch (c) {
        case Category::UserDict: return "user_dict";
        case Category::CustomConfig: return "custom_config";
        case Category::Model: return "model";
    }
    return "other";
}

bool parse_options(const std::string & options_json, Options * out) {
    if (options_json.empty()) return true;
    std::vector<std::pair<std::string, json::Value>> kv;
    std::string err;
    if (!json::parse_flat_object(options_json, &kv, &err)) {
        return false;
    }
    for (const auto & item : kv) {
        if (item.second.kind != json::Value::Bool) continue;
        if (item.first == "include_user_dicts") out->include_user_dicts = item.second.b;
        else if (item.first == "include_custom_configs") out->include_custom_configs = item.second.b;
        else if (item.first == "include_models") out->include_models = item.second.b;
        else if (item.first == "overwrite_existing") out->overwrite_existing = item.second.b;
    }
    return true;
}

}  // namespace

SuzuStatus preview_json(const std::string & source_dir,
                        const std::string & target_user_dir,
                        const std::string & target_models_dir,
                        std::string * out_json) {
    if (!out_json || source_dir.empty() || target_user_dir.empty() || target_models_dir.empty()) {
        return SUZU_E_INVALID_ARGUMENT;
    }

    const fs::path src = path_from_utf8(source_dir);
    std::error_code ec;
    if (!fs::is_directory(src, ec)) {
        return SUZU_E_NOT_FOUND;
    }

    std::vector<MigrationItem> items;
    uint32_t skipped_host = 0;
    collect_items(src, path_from_utf8(target_user_dir), path_from_utf8(target_models_dir),
                  &items, &skipped_host);

    uint32_t user_dict_count = 0;
    uint32_t config_count = 0;
    uint32_t model_count = 0;
    uint32_t conflict_count = 0;
    uint64_t total_bytes = 0;

    for (const auto & it : items) {
        total_bytes += it.size;
        if (it.conflict) ++conflict_count;
        if (it.category == Category::UserDict) ++user_dict_count;
        else if (it.category == Category::CustomConfig) ++config_count;
        else if (it.category == Category::Model) ++model_count;
    }

    std::ostringstream oss;
    oss << "{"
        << "\"source_dir\":" << json::quote(source_dir)
        << ",\"source_readonly\":true"
        << ",\"total_files\":" << items.size()
        << ",\"total_bytes\":" << total_bytes
        << ",\"user_dict_files\":" << user_dict_count
        << ",\"custom_config_files\":" << config_count
        << ",\"model_files\":" << model_count
        << ",\"conflict_files\":" << conflict_count
        << ",\"skipped_host_configs\":" << skipped_host
        << ",\"items\":[";

    const size_t cap = std::min<size_t>(items.size(), 200);
    for (size_t i = 0; i < cap; ++i) {
        if (i > 0) oss << ",";
        const auto & it = items[i];
        oss << "{"
            << "\"category\":" << json::quote(category_name(it.category))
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
    if (!out_result_json || source_dir.empty() || target_user_dir.empty() ||
        target_models_dir.empty() || staging_dir.empty()) {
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
    const fs::path dst_models = path_from_utf8(target_models_dir);
    const fs::path stage_root = path_from_utf8(staging_dir);

    // 防止源目录与目标目录相同导致自我覆盖
    if (fs::weakly_canonical(src, ec) == fs::weakly_canonical(dst_user, ec)) {
        *out_result_json = "{\"error\":\"源目录与 Suzu 目标目录相同，已取消迁移\"}";
        return SUZU_E_VALIDATION;
    }

    std::vector<MigrationItem> items;
    uint32_t skipped_host = 0;
    collect_items(src, dst_user, dst_models, &items, &skipped_host);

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

    // 阶段 1：只读复制到暂存区（不动源目录，不动目标目录）
    for (size_t idx = 0; idx < items.size(); ++idx) {
        const auto & it = items[idx];
        if (it.category == Category::UserDict && !opts.include_user_dicts) continue;
        if (it.category == Category::CustomConfig && !opts.include_custom_configs) continue;
        if (it.category == Category::Model && !opts.include_models) continue;

        if (it.conflict && !opts.overwrite_existing) {
            ++skipped_count;
            continue;
        }

        PlannedCopy pc;
        pc.item = it;
        pc.staged_file = copy_dir / (std::to_string(idx) + ".bin");
        pc.backup_file = backup_dir / (std::to_string(idx) + ".bak");
        pc.had_original = fs::exists(it.target_abs, ec);

        if (!fs::copy_file(it.source_abs, pc.staged_file, fs::copy_options::overwrite_existing, ec)) {
            fs::remove_all(batch_dir, ec);
            *out_result_json = "{\"error\":\"复制源文件到暂存区失败，已中止迁移且未修改任何目标文件\"}";
            return SUZU_E_IO;
        }
        plan.push_back(std::move(pc));
    }

    // 阶段 2：提交到目标目录，失败时严格回滚
    std::vector<PlannedCopy *> applied;
    bool commit_ok = true;
    std::string fail_reason;

    for (auto & pc : plan) {
        fs::create_directories(pc.item.target_abs.parent_path(), ec);
        if (ec) {
            commit_ok = false;
            fail_reason = "无法创建目标子目录";
            break;
        }
        if (pc.had_original) {
            fs::copy_file(pc.item.target_abs, pc.backup_file, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                commit_ok = false;
                fail_reason = "备份已有目标文件失败";
                break;
            }
        }
        fs::copy_file(pc.staged_file, pc.item.target_abs, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            commit_ok = false;
            fail_reason = "写入目标文件失败";
            break;
        }
        applied.push_back(&pc);
    }

    if (!commit_ok) {
        // 逆序回滚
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
        << ",\"skipped_host_configs\":" << skipped_host
        << ",\"copied_bytes\":" << copied_bytes
        << ",\"source_untouched\":true"
        << "}";
    *out_result_json = oss.str();
    return SUZU_OK;
}

}  // namespace suzu::input::migration
