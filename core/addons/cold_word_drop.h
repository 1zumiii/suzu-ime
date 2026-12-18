// 移植自 rime-ice lua/cold_word_drop/filter.lua 与 processor.lua（GPL-3.0）
// 冷词隐藏、降频、删除：
//   - Filter: 惰性有界，前 word_reduce_idx-1 个普通候选直接透传，期间遇到的降频词暂存，
//     前 idx-1 个放完后立即把暂存降频词输出，后续非隐藏/删除候选直接透传（零 180 缓冲）。
//   - 派生候选（Origin::Derived）：按 base_text()（原文字）判定，跟随原候选一起隐藏/删除/降频。
//   - 置顶（pin_cand，默认 Control+t）：高亮候选在当前输入码下固定为首选，再按一次取消；同一输入码可置顶多个，
//     最新的排最前。Filter 把置顶词提到最前并标 Cand::pinned，AI 重排不再挪动它们。只认原候选（不含派生候选）。
//   - 存储：用户目录 suzu/cold_word_drop.tsv；首次不存在时自动从 lua/cold_word_drop/*.lua 单向导入。
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "pipeline/rerank_ledger.h"
#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_cold_word_drop_filter();
std::unique_ptr<pipeline::Processor> make_cold_word_drop_processor();

// 删词表与隐藏表的查询，与过滤器共用同一份存储（快捷键改了表，这里立刻看到）。
// word 为候选原文字，code 为输入码；两者里的空格都会去掉
using ColdWordCheck = std::function<bool(std::string_view word, std::string_view code)>;
ColdWordCheck make_cold_word_check(const std::string & user_dir);

// AI 重排自己新加的候选（来源 Suzu、不在 Rime 菜单里）不经过冷词过滤器：重排结果出来后用这个去掉
// 被删除或在当前输入码下被隐藏的。输入码取候选的 preedit，没有时用 input_compact，与快捷键记表时一致。
// 降频与置顶只作用于上游候选，这里不管
void drop_cold_generated(std::vector<pipeline::Entry> & list, const ColdWordCheck & check,
                         std::string_view input_compact);

// 枚举 suzu/cold_word_drop.tsv 中的强制删词（drop）条目（不含 hide/reduce/pin），供小黑屋恢复列表使用。
std::vector<std::string> list_cold_dropped_words(const std::string & user_dir);

enum class ColdDropRestoreStatus {
    Ok,
    AlreadyRestored,
    IoError,
};

// 从进程内共享存储与 suzu/cold_word_drop.tsv 中移除一条强制删词（drop），立即热生效；
// 不改动 hide/reduce/pin 规则；写盘失败时回滚内存状态。
ColdDropRestoreStatus restore_cold_dropped_word(const std::string & user_dir, const std::string & word);

// 外部（如设备同步）改写 suzu/cold_word_drop.tsv：write 在与删词、置顶、恢复同一把文件锁内执行，
// 返回 true（文件有改动）时随即从文件重载进程内共享表。这样合并写盘与快捷键改表不会互相用旧内容覆盖
void update_cold_word_file(const std::string & user_dir, const std::function<bool()> & write);

// 强制从文件重载进程内共享存储。
void reload_cold_word_store(const std::string & user_dir);

}  // namespace suzu::addons
