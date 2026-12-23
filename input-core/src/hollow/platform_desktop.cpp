#include "hollow/platform.h"

#include "dicts/dict_pack.h"
#include "input/section_file.h"
#include "runtime/engine.h"
#include "runtime/log.h"
#include "settings/grammar.h"
#include "settings/settings.h"

namespace suzu::input::hollow {

void platform_start(const std::string & user_dir) {
    settings::migrate(user_dir);                // 没有 installation.yaml 才是新装
}

void platform_prepare(const std::string & user_dir, const std::string & shared_dir) {
    settings::sync_grammar_patch(user_dir, shared_dir);   // 没装语法模型时停用它（issue #8）
    dict_pack::reconcile(user_dir, shared_dir);           // 安装包换了内置主词库后，删掉不再更新的下载版本
}

void platform_lexicon_changed() { suzu::shared_engine().refresh_lexicon(); }   // AI 候选生成用的那份一起换
void platform_index_ready([[maybe_unused]] const std::string & dir, [[maybe_unused]] const std::vector<std::string> & used) {
#if defined(__APPLE__)
    // Mac 每版从不同的目录读词库，索引按来源路径编号，旧版本留下的认不出来，换上新引擎后统一清掉
    input::drop_unused(dir, used);
#endif
}
void platform_slow_swap(int release_ms, int open_ms) {
    suzu::log_event("engine swap slow: release=%d ms open=%d ms", release_ms, open_ms);
}

}  // namespace suzu::input::hollow
