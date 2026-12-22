// 词典快照的增量：两端都留着上次那份时，只传变化的行，对方拼回完整的一份再照常合并。
// 合并的规则因此与整份同步完全相同；拼不回来、没有上次那份时就传整份。
#pragma once
#include <string>

namespace suzu::input::sync {

// 快照内容的哈希。不计词典名那一行与回车：对方存下来时会换成自己的词典名
std::string snapshot_id(const std::string & snapshot);

// base 到 now 的变化。同步会让全部词的时刻一起后移，移动量只记一次。拼不回原样时返回空，改传整份
std::string make_patch(const std::string & base, const std::string & now);
// base 须是 make_patch 用的那一份（按 snapshot_id 算）。*out 与 now 逐字节相同，对不上时返回 false
bool apply_patch(const std::string & base, const std::string & patch, std::string * out);

}  // namespace suzu::input::sync
