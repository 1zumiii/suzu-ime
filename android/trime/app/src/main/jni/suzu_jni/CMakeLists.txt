# SPDX-FileCopyrightText: 2015 - 2024 Rime community
# SPDX-FileCopyrightText: 2026 1zumiii
#
# SPDX-License-Identifier: GPL-3.0-or-later

get_filename_component(SUZU_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../.." ABSOLUTE)
# session 会带上 input、logic、pipeline 与 addons
foreach(d session client)
  add_subdirectory("${SUZU_REPO_ROOT}/core/${d}" "${CMAKE_BINARY_DIR}/suzu_${d}")
endforeach()

# input-core 里手机端用到的部分。这一组源文件与 input-core/CMakeLists.txt 的 suzu_mobile_host_test 相同，改动时两边一起改
set(_src "${SUZU_REPO_ROOT}/input-core/src")
set(_input_core
  mobile/host.cpp mobile/platform_mobile.cpp api/event_queue.cpp ai/ai_breaker.cpp native/global_init.cpp
  hollow/backend.cpp hollow/config_api.cpp hollow/engine.cpp hollow/legacy_words.cpp hollow/legacy_db.cpp hollow/level_db.cpp
  backend/session_common.cpp backend/deleted_words.cpp
  settings/installation.cpp settings/settings.cpp settings/pleroma.cpp settings/assets.cpp settings/models/model_manager.cpp
  sync/userdb_sync.cpp dicts/install.cpp dicts/user_dicts.cpp util/json_lite.cpp
  # 设备同步（ime-201），只有安卓的 JNI 直接用
  settings/settings_sync.cpp sync/habits_sync.cpp sync/mapping_sync.cpp sync/crypto.cpp sync/store.cpp sync/channel.cpp
  sync/packet_stream.cpp sync/pack.cpp sync/snapshot_patch.cpp sync/session.cpp sync/service.cpp
  # 离线同步（ime-303）
  sync/space_code.cpp sync/bundle.cpp sync/folder_protocol.cpp sync/folder_files.cpp sync/folder_state.cpp
  sync/folder_sync.cpp sync/folder_merge.cpp sync/folder_tasks.cpp)
list(TRANSFORM _input_core PREPEND "${_src}/")
# 离线同步的搬运流程和 WebDAV 适配器，以及设置界面用的 C 接口（与 macOS 共用）
set(_remote_bridge "${SUZU_REPO_ROOT}/macos/SuzuSettings/Sources/Sync")
set(_remote sync/remote/adapters.cpp sync/remote/webdav.cpp sync/remote/transfer.cpp sync/remote/probe.cpp)
list(TRANSFORM _remote PREPEND "${_src}/")
list(APPEND _remote "${_remote_bridge}/RemoteBridge.cpp")

add_library(suzu_jni SHARED
  engine_jni.cc suzu_ai_link.cc suzu_dicts_jni.cc suzu_sync_jni.cc suzu_offline_sync_jni.cc suzu_remote_jni.cc
  ${_input_core} ${_remote}
  "${SUZU_REPO_ROOT}/input-core/third_party/monocypher/monocypher.c")
target_link_libraries(suzu_jni PRIVATE suzu_session suzu_client log)
target_include_directories(suzu_jni PRIVATE
  "${_src}"
  "${_remote_bridge}"
  "${SUZU_REPO_ROOT}/input-core/include"
  "${SUZU_REPO_ROOT}/core"
  "${SUZU_REPO_ROOT}/input-core/third_party/monocypher")
target_compile_options(suzu_jni PRIVATE "-ffile-prefix-map=${SUZU_REPO_ROOT}=.")
