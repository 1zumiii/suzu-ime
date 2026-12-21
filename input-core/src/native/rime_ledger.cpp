// Rime 上屏记录的辅助，见 rime_ledger.h。与 rime_cxx.cpp 相同：先包含业务层头文件，再包含 Rime 头文件。
#include "native/rime_cxx.h"
#include "native/rime_ledger.h"

#include <memory>

#include <rime/context.h>
#include <rime/service.h>

namespace suzu::input::native {

namespace {
thread_local bool g_resetting = false;
}  // namespace

bool key_ledger_resetting() { return g_resetting; }

std::vector<rime::connection> watch_key_ledger(rime::Context * c) {
    // 自上次上屏通知以来组合是否有过内容
    auto dirty = std::make_shared<bool>(false);
    std::vector<rime::connection> out;
    out.push_back(c->commit_notifier().connect([dirty](rime::Context *) { *dirty = false; }));
    out.push_back(c->update_notifier().connect([dirty](rime::Context * ctx) {
        if (ctx->IsComposing()) {
            *dirty = true;
            return;
        }
        if (!*dirty || g_resetting) return;
        *dirty = false;
        // 组合已空：引擎送出空串，上屏历史不记，Memory 没有可学的段落；ascii_composer 清零原始按键
        g_resetting = true;
        ctx->commit_notifier()(ctx);
        g_resetting = false;
    }));
    return out;
}

void record_raw_commit(RimeSid sid, const std::string & text) {
    rime::an<rime::Session> s;
    try {
        s = rime::Service::instance().GetSession(static_cast<rime::SessionId>(sid));
    } catch (...) {
        return;
    }
    if (s && s->context()) s->context()->commit_history().Push(rime::CommitRecord{"raw", text});
}

}  // namespace suzu::input::native
