// 离线同步里核心与搬运模块之间的约定（ime-303）。核心只读写本机的同步目录，搬运模块只在它与远端之间搬文件，
// 两边可能不在同一个进程，所以都能转成一层 JSON。
//
// 同步目录下有两个子目录：
//   in/    远端文件的镜像，由搬运模块写。下载完整、改成正式文件名后核心才认
//   out/   核心写好、要传上去的文件。传上去后搬运模块把同一份放进 in/
//
// 一次任务：核心 begin 给出要读哪些文件；搬运模块读完后反复 advance，每次照结果去重新下载、上传或删除，
// 做完再报告一次，直到没有事情可做。中途断了，下次从头走一遍即可。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace suzu::input::sync {

// 文件名：<空间 id>-<槽位 id>.szsync、<空间 id>.moved。云盘产生的冲突副本等一律不认
std::string bundle_name(const std::string & space, const std::string & slot);
std::string moved_name(const std::string & space);
bool parse_bundle_name(const std::string & name, std::string * space, std::string * slot);

struct Task {
    enum Kind {
        Sync,
        Rotate,        // 更换同步码
        CleanOld,      // 清理换码后留下的旧文件
        RemoveDevice,  // 清理旧设备的包
    } kind = Sync;
    std::string slot;      // RemoveDevice：哪个槽位
    bool force = false;    // 用户已知道有内容读不了或没合并，仍要继续
};

struct Plan {
    uint64_t run = 0;                    // 这次任务的编号。开始了新任务，旧的就作废
    std::string dir;                     // 本机的同步目录
    std::string moved;                   // 最先读的换码标记
    std::string own;                     // 本机的包
    std::vector<std::string> known;      // 见过的包。列表里没有也要按文件名直接读
    std::vector<std::string> spaces;     // 列表里以这些空间 id 开头的包都要读
};

struct Report {
    std::vector<std::string> unread;     // 这次没读到的（断网等），不能当成已删除
    std::vector<std::string> gone;       // 按文件名直接读过，确认远端没有，或刚删掉
    std::vector<std::string> retried;    // 重新下载过的
};

struct Step {
    std::string error;                   // 非空时这次任务到此为止
    bool busy = false;                   // 正在蓝牙同步，或上一步还没做完
    bool moved = false;                  // 同步码已在别的设备上更换，要重新加入
    std::vector<std::string> refetch;    // 校验不过，重新下载一次
    std::vector<std::string> upload;     // 依次上传 out/ 里的这些文件
    std::vector<std::string> erase;      // 从远端删除
    std::vector<std::string> blocked;    // 这些槽位的内容还没合并，等用户决定，没有继续
    bool done() const { return refetch.empty() && upload.empty() && erase.empty(); }
};

std::string to_json(const Task & v);
std::string to_json(const Plan & v);
std::string to_json(const Report & v);
std::string to_json(const Step & v);
bool from_json(const std::string & text, Task * out);
bool from_json(const std::string & text, Plan * out);
bool from_json(const std::string & text, Report * out);
bool from_json(const std::string & text, Step * out);

}  // namespace suzu::input::sync
