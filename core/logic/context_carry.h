// 上文续接：消息发出、点击或换输入框后，光标前往往只剩几个字。这里记着刚打过的文字，眼前的上文太短时接在前面。
// 只放内存，不分输入框；密码框与“不记录”的输入框既不记也不用。
#pragma once
#include <cstdint>
#include <string>

namespace suzu::logic {

class ContextCarry {
public:
    static constexpr int kShort = 30;         // 眼前不足这么多字才接
    static constexpr int kTail = 66;          // 最多接这么多字。固定长度：继续打字时开头不变，推理前缀可以复用
    static constexpr int64_t kKeepSec = 600;  // 超过这么久没有上屏就不再用

    // 上屏后调用。seen 为此刻光标前的上文（含刚上屏的字）：是上一段的延续就更新，否则把上一段封存起来
    void note(const std::string & seen, int64_t now);
    // 眼前的上文 seen 不足 kShort 字时接上之前的文字，否则原样返回。seen 为空时不接
    std::string join(const std::string & seen, int64_t now) const;
    void clear();

private:
    std::u32string past_, cur_;   // past_：已封存的文字；cur_：眼前这一段
    int64_t at_ = 0;
};

}  // namespace suzu::logic
