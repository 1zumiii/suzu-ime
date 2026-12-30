// 保存服务设置前的检查（ime-303）：先列目录，再用一个小文件走一遍写入、读回、列出和删除。哪一步不通就停在哪一步。
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "sync/remote/store.h"

namespace suzu::input::sync::remote {

struct Probe {
    enum class Step { List, Write, Read } step = Step::List;   // 没有通过时停在哪一步
    Result failure;
    bool left_over = false;                  // 小文件没能删掉，不影响使用
    std::vector<std::string> spaces;         // 目录里已有的同步，见 transfer.h 的 spaces_in
    bool ok() const { return failure.error == Error::None; }
};

// name：随机的文件名，不与别的文件重名。cancelled 在每个请求之前查一次
Probe probe(Store & store, const std::string & name, const std::function<bool()> & cancelled = {});

}  // namespace suzu::input::sync::remote
