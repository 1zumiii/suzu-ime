// 候选生成读哪些词典文件。只做文件系统判断，不读词条，便于单独测试。
//
// 词库目录（lexicon_dir，如 cn_dicts）里固定读 8105、base、ext，有 extra.dict.yaml 就一并读。
// 附加词库在词库目录旁边的 suzu_addons/，启用状态以其中的 enabled.txt 为准（与安卓 DictAddons 共用同一份）：
//   - enabled.txt 存在：只读其中列出的 <id>.dict.yaml，文件不存在的跳过；空清单就一个都不读。
//   - enabled.txt 不存在：旧版用文件名表示开关，按目录里所有 <id>.dict.yaml 都启用处理。
//   - 只认 <id>.dict.yaml。<id>.ref.yaml（换算权重用的原稿）和其他文件一律不读。
// 返回顺序固定（附加词库按 id 排序），调用方用它算签名。
#pragma once

#include <string>
#include <vector>

namespace suzu {

std::vector<std::string> lexicon_source_files(const std::string & lexicon_dir);

}  // namespace suzu
