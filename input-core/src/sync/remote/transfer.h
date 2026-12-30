// 搬运（ime-303）：照核心给的计划，在本机的同步目录与远端之间搬文件。与用哪种适配器无关，不接触密钥和包的内容。
// 流程：先读换码标记，再列目录、下载有变化的包，交给核心合并，然后照核心的要求上传和删除。
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "sync/folder_protocol.h"
#include "sync/remote/store.h"

namespace suzu::input::sync::remote {

// 核心一侧。桌面端经控制通道，安卓直接调用
class CorePort {
public:
    virtual ~CorePort() = default;
    virtual bool begin(const Task & task, Plan * out) = 0;                          // 没有开启、正在同步等时返回 false
    virtual Step advance(uint64_t run, const Report & report) = 0;                  // 等这一步做完才返回
    virtual void end(uint64_t run, const std::string & error) = 0;                  // 没做完就停下的原因
};

struct Outcome {
    bool ok = false;
    bool busy = false;                       // 正在蓝牙同步，或还没有开启
    bool moved = false;                      // 同步码已在别的设备上更换
    Result failure;                          // 远端出的错
    std::string error;                       // 核心给的原因
    std::vector<std::string> blocked;        // 见 Step::blocked
};

// server：区分服务器与账号的任意字符串（例如地址与账号的哈希）。变了就不再相信上一个服务器的下载记录。
// cancelled 在每个请求之前查一次
Outcome run(Store & store, CorePort & core, const Task & task, const std::string & server, const std::function<bool()> & cancelled = {});

// 错误的代号，用在 CorePort::end 与界面上，例如 "auth"、"network"
const char * name_of(Error e);

// 失败后多久可以自动再试。failures 为连续失败几次（从 1 起）
struct Retry {
    bool allowed = true;                     // false：等用户处理，不自动重试
    int wait_s = 0;
};
Retry retry_after(const Result & failure, int failures);

// 目录里已有的其他空间（有同步包的），用来在新建前提示加入。只剩换码标记的不算
std::vector<std::string> spaces_in(const std::vector<Entry> & entries);

}  // namespace suzu::input::sync::remote
