// 宿主上文推入层：实现 core/platform/ctxlink.h。
// 前端通过 suzu_session_set_host_context 推入光标前文字，本模块维护当前活跃会话的快照，
// 供推理后端（src/ai/inproc_backend.cpp）经 suzu::ctxlink 接口读取。
#pragma once

#include <cstdint>
#include <string>

struct SuzuSession;

namespace suzu::input {

void ctxlink_end_composition();

// 会话获得焦点或即将处理按键时，把当前活跃会话及其宿主状态同步到 ctxlink。
void ctxlink_bind_session(const SuzuSession * session, const std::string & app_id, bool secure_input,
                          int32_t source, const std::string & text, bool mark_fg_change);

// 前端在任意线程推入宿主上文后调用：若 session 为当前活跃会话且非安全输入，更新快照并触发后台预解码。
void ctxlink_update_host_context(const SuzuSession * session, bool secure_input, int32_t source,
                                 const std::string & text);

// 会话失焦或销毁时调用：若为当前活跃会话则清空，防止跨会话串上文。
void ctxlink_unbind_session(const SuzuSession * session);

}  // namespace suzu::input
