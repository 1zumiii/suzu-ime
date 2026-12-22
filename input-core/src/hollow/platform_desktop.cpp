#include "hollow/platform.h"

#include "dicts/dict_pack.h"
#include "runtime/engine.h"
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

}  // namespace suzu::input::hollow
