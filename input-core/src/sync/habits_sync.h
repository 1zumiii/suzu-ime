// 小黑屋（suzu/cold_word_drop.tsv）与最近用词（recent_words.tsv）的双向合并（ime-201）。
//
// 1. 小黑屋（drop/hide/reduce/pin）：
//    本机另存一份带时间戳的状态表 suzu_sync/cold_state.tsv（每行：alive\tts\tkind\tword\tcode）。
//    导出前对比当前 suzu/cold_word_drop.tsv 与上次状态表：
//      - 新出现的规则标为 alive=1, ts=now
//      - 上次存在但如今消失的规则标为墓碑 alive=0, ts=now（防止恢复后又被另一台设备同步回小黑屋）
//      - 仍存在的规则保留原 ts
//    合并时按同一 (kind, word, code) 取 ts 较大者（LWW-Element-Set），写回 cold_state.tsv，
//    并把全部 alive=1 的条目原子写回 suzu/cold_word_drop.tsv。置顶词保留本机原有的先后，对方新置顶的排在最前。
//
// 2. 最近用词（recent_words.tsv）：
//    每行 ts(秒，取整到分钟)\tword，同一分钟用几次就有几行。合并时同一行取两端较多的次数，按时间升序原子写回；
//    超出 3000 条时只丢对方带来的最老的行，本机的行由 RecentWords::init 归档截断。
#pragma once

#include <cstdint>
#include <string>

namespace suzu::input::sync {

// 导出当前小黑屋状态表（含墓碑），用于发送给对方。失败时返回 false。
bool export_cold_state(const std::string & user_dir, std::string * out, std::string * err, int64_t now_ms_override = 0);

// 合并对方发来的小黑屋状态表，并原子写回 suzu/cold_word_drop.tsv 与 suzu_sync/cold_state.tsv。
// *changed 表示 suzu/cold_word_drop.tsv 内容是否发生变化（用于通知调用方热重载）。返回 false 时也可能为 true：词表已写、状态表没写成。
bool merge_cold_state(const std::string & user_dir, const std::string & remote, bool * changed, std::string * err,
                      int64_t now_ms_override = 0);

// 导出本机 recent_words.tsv（去重截断到最新 3000 条）。文件不存在时返回 true 且 *out 为空。
bool export_recent_words(const std::string & user_dir, std::string * out, std::string * err);

// 合并对方发来的 recent_words.tsv 并原子写回本机 recent_words.tsv。
bool merge_recent_words(const std::string & user_dir, const std::string & remote, bool * changed, std::string * err);

// 离线同步用：在一把锁里取出并入前的内容（*before）、并入 remote（为空时不并入）、取出并入后的内容（*after）。
// 三步之间没有空隙，别处的改动要么在 before 里，要么留到下一次。before、after 可为空
bool exchange_cold_state(const std::string & user_dir, const std::string * remote, std::string * before, std::string * after,
                         bool * changed, std::string * err, int64_t now_ms_override = 0);
bool exchange_recent_words(const std::string & user_dir, const std::string * remote, std::string * before, std::string * after,
                           bool * changed, std::string * err);

}  // namespace suzu::input::sync
