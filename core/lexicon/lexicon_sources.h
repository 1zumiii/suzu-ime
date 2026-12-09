// 候选生成读哪些词典文件。只做文件系统判断，不读词条，便于单独测试。
//
// 内置词库目录（lexicon_dir，如 cn_dicts）固定读 8105、base、ext，有 extra.dict.yaml 就一并读。
// 用户资源在用户目录（user_dir）里，单独传入，不从内置词库的位置推导（Mac 的内置词库在只读的应用包里）。
// user_dir 为空时沿用旧约定：取 lexicon_dir 的上一级（安卓的 cn_dicts 就在用户目录里）。
//
// 附加词库在 user_dir/suzu_addons/，启用状态以其中的 enabled.txt 为准（与安卓 DictAddons 共用同一份）：
//   - 清单存在且读得出：只读其中列出的 <id>.dict.yaml，文件不存在的跳过；空清单一个都不读。
//   - 清单不存在：旧版用文件名表示开关，按目录里所有 <id>.dict.yaml 都启用处理。
//   - 清单存在但读不出（权限、损坏）：一个都不读，不回退到“全部启用”。
//   - 任何情况下只认 <id>.dict.yaml。<id>.ref.yaml（换算权重用的原稿）和其他文件一律不读。
// 用户导入的词库在 user_dir/suzu_dicts/active.txt 记着当前生效的合并词库（pack=<名字>），读 user_dir/<名字>.dict.yaml。
// 这份文件和 Rime 的 translator/packs 是同一份，只在构建验证通过后才写进 active.txt。
// 返回顺序固定（附加词库按 id 排序，用户词库最后），调用方用它算签名。
#pragma once

#include <string>
#include <vector>

namespace suzu {

enum class AddonListState { Missing, Read, Unreadable };

struct LexiconSources {
    std::vector<std::string> files;
    AddonListState addon_list = AddonListState::Missing;
};

LexiconSources lexicon_sources(const std::string & lexicon_dir, const std::string & user_dir = "");
std::vector<std::string> lexicon_source_files(const std::string & lexicon_dir, const std::string & user_dir = "");

// 用户导入词库当前生效的合并词库名（suzu_dicts/active.txt 的 pack=）；没有时为空
std::string active_user_dict_pack(const std::string & user_dir);

}  // namespace suzu
