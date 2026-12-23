// 准备引擎时各端不同的步骤。桌面端见 platform_desktop.cpp，手机端见 mobile/platform_mobile.cpp。
#pragma once
#include <string>
#include <vector>

namespace suzu::input::hollow {

void platform_start(const std::string & user_dir);                                      // 启动时，建 installation.yaml 之前
void platform_prepare(const std::string & user_dir, const std::string & shared_dir);    // 每次合并配置之前
void platform_lexicon_changed();                                                        // 换上了另一份合并词库
void platform_index_ready(const std::string & dir, const std::vector<std::string> & used);   // 新引擎的索引都备好了
void platform_slow_swap(int release_ms, int open_ms);                                    // 换引擎用了很久：记一笔

}  // namespace suzu::input::hollow
