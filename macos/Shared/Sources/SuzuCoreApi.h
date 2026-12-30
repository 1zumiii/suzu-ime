// 输入法进程不在链接时绑定输入核心，而是用 dlopen 打开某个版本目录里的核心，通过这张函数表调用。
// 升级时可以在同一进程里换上新版本的核心（见 CoreSwap.swift）。
#pragma once
#include "suzu_core.h"

#define SUZU_API_FN(name) __typeof__(&name) _Nonnull name

typedef struct SuzuCoreApi {
  SUZU_API_FN(suzu_core_handshake);
  SUZU_API_FN(suzu_string_free);
  SUZU_API_FN(suzu_core_create);
  SUZU_API_FN(suzu_core_destroy);
  SUZU_API_FN(suzu_core_mark_planned_exit);
  SUZU_API_FN(suzu_core_deploy);
  SUZU_API_FN(suzu_core_deploy_state);
  SUZU_API_FN(suzu_core_sync_user_data);
  SUZU_API_FN(suzu_core_config_get_json);
  SUZU_API_FN(suzu_core_schema_list_json);
  SUZU_API_FN(suzu_core_ai_get_status);
  SUZU_API_FN(suzu_core_ai_set_enabled);
  SUZU_API_FN(suzu_core_ai_reset_breaker);
  SUZU_API_FN(suzu_core_diagnostics_json);
  SUZU_API_FN(suzu_core_cursor_swap);
  SUZU_API_FN(suzu_core_cursor_swap_cancel);
  SUZU_API_FN(suzu_core_reload_settings);
  SUZU_API_FN(suzu_snapshot_release);
  SUZU_API_FN(suzu_session_create);
  SUZU_API_FN(suzu_session_destroy);
  SUZU_API_FN(suzu_session_activate);
  SUZU_API_FN(suzu_session_deactivate);
  SUZU_API_FN(suzu_session_process_key);
  SUZU_API_FN(suzu_session_command);
  SUZU_API_FN(suzu_session_snapshot);
  SUZU_API_FN(suzu_session_set_option);
  SUZU_API_FN(suzu_session_get_option);
  SUZU_API_FN(suzu_session_select_schema);
  SUZU_API_FN(suzu_session_set_host_context);
  /* 可选符号（热更新兼容旧版核心） */
  __typeof__(&suzu_core_rebuild_index) _Nullable suzu_core_rebuild_index;
  __typeof__(&suzu_core_deleted_words_list_json) _Nullable suzu_core_deleted_words_list_json;
  __typeof__(&suzu_core_deleted_word_restore_json) _Nullable suzu_core_deleted_word_restore_json;
  __typeof__(&suzu_core_phrases_list_json) _Nullable suzu_core_phrases_list_json;
  __typeof__(&suzu_core_phrases_remove) _Nullable suzu_core_phrases_remove;
  __typeof__(&suzu_core_phrases_remove_matching) _Nullable suzu_core_phrases_remove_matching;
  __typeof__(&suzu_core_phrases_clear) _Nullable suzu_core_phrases_clear;
  /* 带页令牌的候选操作（ime-136） */
  __typeof__(&suzu_session_page_command) _Nullable suzu_session_page_command;
  /* 设备同步（ime-201） */
  __typeof__(&suzu_sync_create) _Nullable suzu_sync_create;
  __typeof__(&suzu_sync_destroy) _Nullable suzu_sync_destroy;
  __typeof__(&suzu_sync_identity_json) _Nullable suzu_sync_identity_json;
  __typeof__(&suzu_sync_peers_json) _Nullable suzu_sync_peers_json;
  __typeof__(&suzu_sync_pair_linked) _Nullable suzu_sync_pair_linked;
  __typeof__(&suzu_sync_confirm) _Nullable suzu_sync_confirm;
  __typeof__(&suzu_sync_now) _Nullable suzu_sync_now;
  __typeof__(&suzu_sync_set_peer) _Nullable suzu_sync_set_peer;
  __typeof__(&suzu_sync_forget) _Nullable suzu_sync_forget;
  __typeof__(&suzu_sync_link_open) _Nullable suzu_sync_link_open;
  __typeof__(&suzu_sync_link_start) _Nullable suzu_sync_link_start;
  __typeof__(&suzu_sync_link_packet) _Nullable suzu_sync_link_packet;
  __typeof__(&suzu_sync_link_ready) _Nullable suzu_sync_link_ready;
  __typeof__(&suzu_sync_link_close) _Nullable suzu_sync_link_close;
  __typeof__(&suzu_sync_link_free) _Nullable suzu_sync_link_free;
  /* 离线同步（ime-303） */
  __typeof__(&suzu_sync_send_offer) _Nullable suzu_sync_send_offer;
  __typeof__(&suzu_sync_accept_offers) _Nullable suzu_sync_accept_offers;
  __typeof__(&suzu_sync_offline_create) _Nullable suzu_sync_offline_create;
  __typeof__(&suzu_sync_offline_join) _Nullable suzu_sync_offline_join;
  __typeof__(&suzu_sync_offline_leave) _Nullable suzu_sync_offline_leave;
  __typeof__(&suzu_sync_offline_code) _Nullable suzu_sync_offline_code;
  __typeof__(&suzu_sync_offline_status_json) _Nullable suzu_sync_offline_status_json;
  __typeof__(&suzu_sync_offline_set) _Nullable suzu_sync_offline_set;
  __typeof__(&suzu_sync_offline_begin) _Nullable suzu_sync_offline_begin;
  __typeof__(&suzu_sync_offline_advance) _Nullable suzu_sync_offline_advance;
  __typeof__(&suzu_sync_offline_end) _Nullable suzu_sync_offline_end;
  __typeof__(&suzu_sync_offline_invite) _Nullable suzu_sync_offline_invite;
} SuzuCoreApi;

/* 打开 path 处的核心动态库并填好函数表。成功时返回的表与库一直有效，不卸载：
 * dlclose 卸不掉 C++ 库，旧核心只留映射、不再执行。失败时返回 NULL，原因写进 error_buf。 */
const SuzuCoreApi *_Nullable suzu_core_api_load(const char *_Nonnull path, char *_Nonnull error_buf,
                                                unsigned long error_len);
