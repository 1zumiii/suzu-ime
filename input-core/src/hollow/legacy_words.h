// 旧用户词库（Rime 的 userdb）与新用户词之间的换算：导入旧库、与别的设备交换快照。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "input/user_words.h"

namespace suzu::input::hollow {

struct LegacyWords {
    std::vector<suzu::input::UserWords::Entry> entries;
    uint64_t tick = 0;
    size_t skipped = 0;          // 读音不是普通拼音等，搬不过来的
    bool damaged = false;        // 文件有损坏或不是用户词库的快照，entries 是读得出的部分
    bool unreadable = false;     // 有文件暂时打不开，entries 不全
};

// prefix：文字表（英文）的词在读音前加“/”，与拼音分开；拼音词为空串
std::optional<suzu::input::UserWords::Entry> from_legacy(const std::string & key, int commits, double dee, uint64_t tick,
                                                         const std::string & prefix);

// 旧词库目录的特征（大小与修改时间）；没有这个词库时为空串。变了才需要重新导入
std::string legacy_signature(const std::string & user_dir, const std::string & name);
// 只读原件，不加锁也不改动。一个词都读不出来时为空
std::optional<LegacyWords> read_legacy(const std::string & user_dir, const std::string & name, const std::string & prefix);

// Rime 的文本快照（<同步目录>/<设备>/<词典>.userdb.txt）
LegacyWords parse_snapshot(const std::string & text, const std::string & prefix);
uint64_t snapshot_tick(const std::string & path);   // 只看文件头；没有这个文件或不是快照时为 0
std::string write_snapshot(const suzu::input::UserWords & words, const std::string & name, const std::string & user_id,
                           const std::string & prefix);

}  // namespace suzu::input::hollow
