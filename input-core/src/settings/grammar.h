// 语法模型（万象 LTS，wanxiang-lts-zh-hans.gram）没装时自动停用（issue #8）。
//
// 方案在 __patch 链末尾以 suzu_grammar:/patch? 引用用户目录的 suzu_grammar.yaml。设置页的“语法模型”开关停用时写入
// 这个补丁（清空 grammar/language 等），启用时删掉。没下载语法模型时原先没人写补丁，方案仍指向不存在的文件，
// librime 每建一个会话就加载失败一次、打三行错误日志（一位用户 5 小时 5300 多条）。
// 这里在每次部署前同步：没有模型文件且没有补丁时写入带自动标记的补丁；模型装上后只删带标记的那份，
// 用户手动停用写的补丁不动。
#pragma once

#include <string>

namespace suzu::input::settings {

inline constexpr char kGrammarFile[] = "wanxiang-lts-zh-hans.gram";
inline constexpr char kGrammarPatchFile[] = "suzu_grammar.yaml";
// 自动写入的补丁首行，设置页据此把它当作“未安装”而不是“已停用”（windows/SuzuSettings/Services/GrammarSwitch.cs）
inline constexpr char kGrammarAutoMarker[] = "# suzu: auto (grammar model not installed)";

// 返回 true 表示改了补丁（写入或删除），需要完整部署一次
bool sync_grammar_patch(const std::string & user_data_dir, const std::string & shared_data_dir);

}  // namespace suzu::input::settings
