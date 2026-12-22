// 快照的组装：先在 SnapshotData 里用 C++ 类型填好内容，再一次性打包成一块连续内存的 SuzuSnapshot。
// 打包结果只读，用 suzu_snapshot_release（free）整块释放，可在任意线程读取与释放。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "suzu_core.h"

namespace suzu::input {

struct CandidateData {
    std::string text;
    std::optional<std::string> comment;
    std::optional<std::string> label;
    uint32_t flags = 0;

    bool operator==(const CandidateData & o) const {
        return text == o.text && comment == o.comment && label == o.label && flags == o.flags;
    }
};

struct SnapshotData {
    bool handled = false;
    std::optional<std::string> commit_text;

    std::string preedit;
    int32_t preedit_caret = 0;
    int32_t preedit_sel_start = 0;
    int32_t preedit_sel_end = 0;
    std::optional<std::string> commit_preview;
    std::optional<std::string> raw_input;

    std::vector<CandidateData> candidates;
    int32_t highlighted = -1;
    uint32_t page_size = 0;
    uint32_t page_no = 0;
    bool is_last_page = true;

    std::string schema_id;
    std::string schema_name;
    bool composing = false;
    bool ascii_mode = false;
    bool full_shape = false;
    bool simplified = false;
    bool ascii_punct = false;
    int32_t ai_state = SUZU_AI_DISABLED;
    uint64_t page_token = 0;
    uint64_t commit_id = 0;
};

// 相对上一份快照的变化（SUZU_CHANGED_*）。prev 为空表示会话的第一份快照，全部算作变化。
uint32_t diff_changes(const SnapshotData * prev, const SnapshotData & cur);

// 打包。内存不足时返回 nullptr。
const SuzuSnapshot * build_snapshot(const SnapshotData & data, uint64_t serial, uint32_t changed);

}  // namespace suzu::input
