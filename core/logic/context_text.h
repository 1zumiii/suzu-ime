// 上文的净化与按键分类（原 ai_rerank_app_ctx.lua 与 ai_rerank_processor.lua 里的同名函数）。
#pragma once
#include <optional>
#include <string>

namespace suzu::logic {

// 从光标处往回取，遇到明显不是自然语言的字符（路径、代码符号、终端框线）或超过 10 个的连续英文数字就截断；
// 截完不足 2 个字返回空串。最多看末尾 look + 1 个字符。
// 默认 128：模型上文窗口是 96 字（EngineConfig::context_chars），留出被截掉的标点和英文。
// 原 Lua 版是 80，与冻结的 Lua 参考做差分时传 80
constexpr int kContextLookChars = 128;
std::string clean_context(const std::string & text, int look = kContextLookChars);

// 去掉全部空白（Lua 的 gsub("%s+", "")：空格、\t、\n、\v、\f、\r）
std::string strip_spaces(const std::string & text);

// 处理器的编辑键：退格、删除、导航、回车，以及撤销、重做、粘贴、剪切（ai_rerank_processor.is_edit_key）
bool processor_edit_key(const std::string & repr);
// 上文接入层的编辑键（ai_rerank_app_ctx.is_edit_key，与上面的差别在 Return 的判定方式）
bool app_ctx_edit_key(const std::string & repr);

// 编辑键按对光标前文字的影响分类（只看按键本身）。Backspace 是不带修饰键的退格，Delete 是不带修饰键的向后删除，
// 都可能在光标与选区已知时推算结果；Other 是其余编辑键（带修饰键的删除、导航、回车、撤销、粘贴等），结果无法推算。
// Caps Lock 的 Lock+ 前缀不算修饰键
enum class EditKey { None, Backspace, Delete, Other, Word };   // Word：带修饰键往前删一个词，只有前端报告时才有
EditKey edit_key_kind(const std::string & repr);

// 去掉最后一个字（一个码位），用于推算宿主退格后的文字。空串返回空串。
// 最后一个字属于组合序列（零宽连接符、变体选择符、组合附加符、肤色修饰、区域旗帜、标签字符、键帽）时，
// 宿主一次删掉多少无法确定，返回空值；非法 UTF-8 也返回空值
std::optional<std::string> drop_last_char(const std::string & text);

// 拼接刚上屏的 extra，若 base 末尾已包含 extra 则不重复追加
std::string append_commit_once(const std::string & base, const std::string & extra);

// 造词工坊下一段模型上文还原：仅当 active 且 raw_ctx 末尾完整匹配 surface 时，
// 把最后这一次 surface 替换为 semantic（不替换上文中较早的同文）。
std::string apply_formula_context(const std::string & raw_ctx, const std::string & surface,
                                  const std::string & semantic, bool active);

}  // namespace suzu::logic
