#include "ai/ctxlink_host.h"

#include <mutex>
#include <string>

#include "platform/ctxlink.h"
#include "suzu_core.h"

#if defined(SUZU_NATIVE_PIPELINE)
#include "native/global_init.h"
#endif

#if defined(SUZU_HAS_AI)
#include "runtime/engine.h"
#endif

namespace suzu::input {

namespace {

struct HostContextState {
    std::mutex mu;
    const SuzuSession * active_session = nullptr;
    std::string active_app_id;
    bool secure_input = false;
    bool valid = false;
    int32_t source = SUZU_CONTEXT_NONE;
    std::string text;
    bool fg_changed = false;
    // 宿主文字被改过（编辑键、点击、英文直通），前端还没推来新快照。按键时带来的旧快照不能再用
    bool stale = false;
};

HostContextState & state() {
    static HostContextState s;
    return s;
}

const char * source_name(int32_t source) {
    switch (source) {
        case SUZU_CONTEXT_AX:  return "ax";
        case SUZU_CONTEXT_UIA: return "uia";
        case SUZU_CONTEXT_TSF: return "tsf";
        default:               return nullptr;
    }
}

void maybe_prepare_async(const std::string & text) {
#if defined(SUZU_HAS_AI)
    if (text.empty()) return;
#if defined(SUZU_NATIVE_PIPELINE)
    if (!native::can_prepare_raw_context()) return;
#endif
    // 去掉空白字符后做后台预解码（与业务层的上文接入层 AppContext 一致）。
    // Engine::prepare 线程安全且不阻塞；模型未就绪时仅按需触发加载并立即返回。
    std::string compact;
    compact.reserve(text.size());
    for (unsigned char ch : text) {
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') {
            compact.push_back(static_cast<char>(ch));
        }
    }
    if (compact.size() >= 6) {
        suzu::shared_engine().prepare(compact);
    }
#else
    (void)text;
#endif
}

}  // namespace

void ctxlink_end_composition() {
#if defined(SUZU_HAS_AI)
    suzu::shared_engine().end_composition();
#endif
}

void ctxlink_bind_session(const SuzuSession * session, const std::string & app_id, bool secure_input,
                          int32_t source, const std::string & text, bool mark_fg_change) {
    auto & st = state();
    std::lock_guard<std::mutex> lock(st.mu);
    if (st.active_session != session || st.active_app_id != app_id || st.secure_input != secure_input)
        ctxlink_end_composition();
    if (mark_fg_change && (st.active_session != session || st.active_app_id != app_id)) {
        st.fg_changed = true;
    }
    if (st.active_session != session) st.stale = false;   // 换了会话：新会话的快照是它自己的
    st.active_session = session;
    st.active_app_id = app_id;
    st.secure_input = secure_input;
    if (secure_input || source == SUZU_CONTEXT_NONE || text.empty() || st.stale) {
        st.valid = false;
        st.source = SUZU_CONTEXT_NONE;
        st.text.clear();
    } else {
        st.valid = true;
        st.source = source;
        st.text = text;
    }
}

void ctxlink_update_host_context(const SuzuSession * session, bool secure_input, int32_t source,
                                 const std::string & text) {
    bool should_prepare = false;
    {
        auto & st = state();
        std::lock_guard<std::mutex> lock(st.mu);
        if (st.active_session != session) return;
        if (st.secure_input != secure_input) ctxlink_end_composition();
        st.stale = false;   // 前端推来的新快照（为空也算）
        st.secure_input = secure_input;
        if (secure_input || source == SUZU_CONTEXT_NONE || text.empty()) {
            st.valid = false;
            st.source = SUZU_CONTEXT_NONE;
            st.text.clear();
        } else {
            st.valid = true;
            st.source = source;
            st.text = text;
            should_prepare = true;
        }
    }
    if (should_prepare) {
        maybe_prepare_async(text);
    }
}

void ctxlink_unbind_session(const SuzuSession * session) {
    auto & st = state();
    std::lock_guard<std::mutex> lock(st.mu);
    if (st.active_session != session) return;
    ctxlink_end_composition();
    st.active_session = nullptr;
    st.active_app_id.clear();
    st.stale = false;
    st.secure_input = false;
    st.valid = false;
    st.source = SUZU_CONTEXT_NONE;
    st.text.clear();
}

}  // namespace suzu::input

namespace suzu::ctxlink {

bool pick(std::string & text, const char *& source) {
    auto & st = suzu::input::state();
    std::lock_guard<std::mutex> lock(st.mu);
    if (st.secure_input || !st.valid || st.text.empty()) return false;
    const char * src = suzu::input::source_name(st.source);
    if (!src) return false;
    text = st.text;
    source = src;
    return true;
}

void kick() {
    // 推入模式下，前端会在上屏后主动通过 suzu_session_set_host_context 推入新上文。
}

void edit_reset() {
    auto & st = suzu::input::state();
    std::lock_guard<std::mutex> lock(st.mu);
    st.valid = false;
    st.stale = true;
    st.text.clear();
}

void invalidate() {
    auto & st = suzu::input::state();
    std::lock_guard<std::mutex> lock(st.mu);
    st.valid = false;
    st.stale = true;
    st.text.clear();
}

bool fg_changed() {
    auto & st = suzu::input::state();
    std::lock_guard<std::mutex> lock(st.mu);
    const bool changed = st.fg_changed;
    st.fg_changed = false;
    return changed;
}

bool click_happened() {
    return false;
}

}  // namespace suzu::ctxlink
