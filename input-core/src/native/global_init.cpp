#include "native/global_init.h"

#include <mutex>

#include "logic/recent_words.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"
#include "logic/runtime_overrides.h"
#include "native/ai_link.h"
#include "native/global_state.h"
#include "settings/pleroma.h"

namespace suzu::input::native {

bool can_prepare_raw_context() {
    std::unique_lock<std::recursive_mutex> lk(logic::shared().mu, std::try_to_lock);
    return lk.owns_lock() && !global_state().formula_ctx.active;
}

void native_global_init(const std::string & user_dir) {
    static std::once_flag once;
    std::call_once(once, [&] {
        std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
        if (!user_dir.empty()) ai_set_log_dir(user_dir);
        logic::RerankProcessor::reset_globals();
        logic::shared().filter_cache.reset();
        // 组合推理加载前与设置页、Android 加载计划走同一检查：记下的大小与词表校验值都对上才加载
        logic::set_pleroma_check([](const std::string & ud, const logic::RuntimeOverrides::Snapshot & snapshot) {
            return pleroma::load_ready(ud, snapshot.values);
        });
    });
}


}  // namespace suzu::input::native
