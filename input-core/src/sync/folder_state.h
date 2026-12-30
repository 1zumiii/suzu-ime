// 离线同步在本机的记录与文件读写（ime-303）。记录里有同步码，文件权限 0600。
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "sync/bundle.h"
#include "sync/folder_files.h"
#include "sync/folder_protocol.h"

namespace suzu::input::sync {

using PartFlags = std::array<bool, kParts>;
using PartSums = std::array<std::string, kParts>;

// 远端的一个包（别的设备的，或本机换掉的槽位）
struct SlotRecord {
    uint64_t seq = 0;            // 见过的最大序号
    std::string hash;            // 最近一次读懂的文件
    std::string trouble;         // 读不了或没合并完的原因：damaged / newer / rollback / content，没有问题时为空
    std::string device, name, platform;
    int64_t time_ms = 0;
    PartSums have, merged;       // 包里各类内容的摘要，与已并入的
    uint64_t words_tick = 0;     // 并入词频后本机词库的时刻。词库比它还早，说明被清空或换回了旧的，要重新并入
    bool carried = false;        // 本机的包写于并入它之后，删掉它不会丢内容
};

struct Space {
    std::string code, slot;      // 同步码与本机的槽位
    SpaceKey key;                // 由 code 派生，不存
    uint64_t seq = 0;
    std::string confirmed;       // 在远端读到过的、本机写的标记
    std::vector<std::string> markers;   // 写过但还没在远端读到的。上传报错时可能其实已经写入，所以都要认得
    bool marked = false;         // 换码标记已经留在这个旧空间里
    std::map<std::string, SlotRecord> slots;

    std::string own() const { return bundle_name(key.id, slot); }
};

struct FolderState {
    std::optional<Space> cur;
    std::optional<Space> next;   // 正在更换同步码：新码先存下来，中断后接着用它
    bool next_force = false;     // 用户同意在有包读不了时继续更换
    PartSums next_base;          // 新包里的内容
    std::vector<Space> old;      // 换掉的，等用户清理
    PartFlags on{{true, true, true, true}};
    PartSums base;               // 上次结束时本机各类内容的摘要。与它不同，说明之后本机有新改动
    bool dirty = false;          // 有新改动还没写进包里
    bool moved = false;          // 同步码已在别的设备上更换
    std::string moved_by;
    std::string uploaded;        // 最近一次确认传上去的包的哈希
    int64_t last_check_ms = 0, last_upload_ms = 0;
    std::string error;           // 最近一次没做完的原因
};

namespace folder {

enum class Loaded { None, Ok, Broken };
Loaded load_state(const fs::path & file, FolderState * out);
bool save_state(const fs::path & file, const FolderState & s);

// 停用时记下本机在这个空间里的编号，再加入时接着用，否则别的设备会看到两台一样的。不含同步码
bool remember_slot(const fs::path & file, const Space & s);
void recall_slot(const fs::path & file, Space * s);

std::string hash(const std::string & data);
// 随机的 16 位十六进制，用作槽位 id 与写入标记。没有随机数时返回空
std::string random_id();

}  // namespace folder

}  // namespace suzu::input::sync
