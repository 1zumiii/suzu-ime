#include "SuzuCoreApi.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

const SuzuCoreApi *suzu_core_api_load(const char *path, char *error_buf, unsigned long error_len) {
  void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    snprintf(error_buf, error_len, "%s", dlerror());
    return NULL;
  }
  SuzuCoreApi *api = calloc(1, sizeof *api);
  if (!api) {
    snprintf(error_buf, error_len, "out of memory");
    return NULL;
  }
#define SUZU_LOAD(name)                                                       \
  do {                                                                        \
    void *sym = dlsym(lib, #name);                                            \
    if (!sym) {                                                               \
      snprintf(error_buf, error_len, "missing symbol %s", #name);           \
      free(api);                                                              \
      return NULL;                                                            \
    }                                                                         \
    *(void **)&api->name = sym;                                               \
  } while (0)
  SUZU_LOAD(suzu_core_handshake);
  SUZU_LOAD(suzu_string_free);
  SUZU_LOAD(suzu_core_create);
  SUZU_LOAD(suzu_core_destroy);
  SUZU_LOAD(suzu_core_mark_planned_exit);
  SUZU_LOAD(suzu_core_deploy);
  SUZU_LOAD(suzu_core_deploy_state);
  SUZU_LOAD(suzu_core_sync_user_data);
  SUZU_LOAD(suzu_core_config_get_json);
  SUZU_LOAD(suzu_core_schema_list_json);
  SUZU_LOAD(suzu_core_ai_get_status);
  SUZU_LOAD(suzu_core_ai_set_enabled);
  SUZU_LOAD(suzu_core_ai_reset_breaker);
  SUZU_LOAD(suzu_core_diagnostics_json);
  SUZU_LOAD(suzu_core_cursor_swap);
  SUZU_LOAD(suzu_core_cursor_swap_cancel);
  SUZU_LOAD(suzu_core_reload_settings);
  SUZU_LOAD(suzu_snapshot_release);
  SUZU_LOAD(suzu_session_create);
  SUZU_LOAD(suzu_session_destroy);
  SUZU_LOAD(suzu_session_activate);
  SUZU_LOAD(suzu_session_deactivate);
  SUZU_LOAD(suzu_session_process_key);
  SUZU_LOAD(suzu_session_command);
  SUZU_LOAD(suzu_session_snapshot);
  SUZU_LOAD(suzu_session_set_option);
  SUZU_LOAD(suzu_session_get_option);
  SUZU_LOAD(suzu_session_select_schema);
  SUZU_LOAD(suzu_session_set_host_context);
#undef SUZU_LOAD
  *(void **)&api->suzu_core_rebuild_index = dlsym(lib, "suzu_core_rebuild_index");
  *(void **)&api->suzu_core_deleted_words_list_json = dlsym(lib, "suzu_core_deleted_words_list_json");
  *(void **)&api->suzu_core_deleted_word_restore_json = dlsym(lib, "suzu_core_deleted_word_restore_json");
  *(void **)&api->suzu_core_phrases_list_json = dlsym(lib, "suzu_core_phrases_list_json");
  *(void **)&api->suzu_core_phrases_remove = dlsym(lib, "suzu_core_phrases_remove");
  *(void **)&api->suzu_core_phrases_remove_matching = dlsym(lib, "suzu_core_phrases_remove_matching");
  *(void **)&api->suzu_core_phrases_clear = dlsym(lib, "suzu_core_phrases_clear");
  *(void **)&api->suzu_session_page_command = dlsym(lib, "suzu_session_page_command");
  *(void **)&api->suzu_sync_create = dlsym(lib, "suzu_sync_create");
  *(void **)&api->suzu_sync_destroy = dlsym(lib, "suzu_sync_destroy");
  *(void **)&api->suzu_sync_identity_json = dlsym(lib, "suzu_sync_identity_json");
  *(void **)&api->suzu_sync_peers_json = dlsym(lib, "suzu_sync_peers_json");
  *(void **)&api->suzu_sync_pair_linked = dlsym(lib, "suzu_sync_pair_linked");
  *(void **)&api->suzu_sync_confirm = dlsym(lib, "suzu_sync_confirm");
  *(void **)&api->suzu_sync_now = dlsym(lib, "suzu_sync_now");
  *(void **)&api->suzu_sync_set_peer = dlsym(lib, "suzu_sync_set_peer");
  *(void **)&api->suzu_sync_forget = dlsym(lib, "suzu_sync_forget");
  *(void **)&api->suzu_sync_link_open = dlsym(lib, "suzu_sync_link_open");
  *(void **)&api->suzu_sync_link_start = dlsym(lib, "suzu_sync_link_start");
  *(void **)&api->suzu_sync_link_packet = dlsym(lib, "suzu_sync_link_packet");
  *(void **)&api->suzu_sync_link_ready = dlsym(lib, "suzu_sync_link_ready");
  *(void **)&api->suzu_sync_link_close = dlsym(lib, "suzu_sync_link_close");
  *(void **)&api->suzu_sync_link_free = dlsym(lib, "suzu_sync_link_free");
  *(void **)&api->suzu_sync_send_offer = dlsym(lib, "suzu_sync_send_offer");
  *(void **)&api->suzu_sync_accept_offers = dlsym(lib, "suzu_sync_accept_offers");
  *(void **)&api->suzu_sync_offline_create = dlsym(lib, "suzu_sync_offline_create");
  *(void **)&api->suzu_sync_offline_join = dlsym(lib, "suzu_sync_offline_join");
  *(void **)&api->suzu_sync_offline_leave = dlsym(lib, "suzu_sync_offline_leave");
  *(void **)&api->suzu_sync_offline_code = dlsym(lib, "suzu_sync_offline_code");
  *(void **)&api->suzu_sync_offline_status_json = dlsym(lib, "suzu_sync_offline_status_json");
  *(void **)&api->suzu_sync_offline_set = dlsym(lib, "suzu_sync_offline_set");
  *(void **)&api->suzu_sync_offline_begin = dlsym(lib, "suzu_sync_offline_begin");
  *(void **)&api->suzu_sync_offline_advance = dlsym(lib, "suzu_sync_offline_advance");
  *(void **)&api->suzu_sync_offline_end = dlsym(lib, "suzu_sync_offline_end");
  *(void **)&api->suzu_sync_offline_invite = dlsym(lib, "suzu_sync_offline_invite");
  return api;
}
