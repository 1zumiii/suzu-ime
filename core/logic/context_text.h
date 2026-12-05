// 上文的净化与按键分类（原 ai_rerank_app_ctx.lua 与 ai_rerank_processor.lua 里的同名函数）。
#pragma once
#include <string>

namespace suzu::logic {

// 从光标处往回取，遇到明显不是自然语言的字符（路径、代码符号、终端框线）或超过 10 个的连续英文数字就截断；
// 截完不足 2 个字返回空串。最多看末尾 81 个字符
std::string clean_context(const std::string & text);

// 去掉全部空白（Lua 的 gsub("%s+", "")：空格、\t、\n、\v、\f、\r）
std::string strip_spaces(const std::string & text);

// 处理器的编辑键：退格、删除、导航、回车，以及撤销、重做、粘贴、剪切（ai_rerank_processor.is_edit_key）
bool processor_edit_key(const std::string & repr);
// 上文接入层的编辑键（ai_rerank_app_ctx.is_edit_key，与上面的差别在 Return 的判定方式）
bool app_ctx_edit_key(const std::string & repr);

}  // namespace suzu::logic
