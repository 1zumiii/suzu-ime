# SPDX-FileCopyrightText: 2015 - 2024 Rime community
#
# SPDX-License-Identifier: GPL-3.0-or-later

find_package(Opencc REQUIRED)

# Suzu：业务层、候选管线、方案工具与推理客户端（core/），以及原生候选管线（input-core/src/native）
get_filename_component(SUZU_REPO_ROOT "${CMAKE_SOURCE_DIR}/../../../../../.." ABSOLUTE)
add_subdirectory("${SUZU_REPO_ROOT}/core/logic" suzu_logic)
add_subdirectory("${SUZU_REPO_ROOT}/core/pipeline" suzu_pipeline)
add_subdirectory("${SUZU_REPO_ROOT}/core/addons" suzu_addons)
add_subdirectory("${SUZU_REPO_ROOT}/core/client" suzu_client)

aux_source_directory(. RIME_JNI_SOURCES)
add_library(rime_jni SHARED ${RIME_JNI_SOURCES}
  "${SUZU_REPO_ROOT}/input-core/src/native/rime_cxx.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/native/rime_ledger.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/native/session.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/native/global_init.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/dicts/user_dicts.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/dicts/install.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/dicts/deploy.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/settings/pleroma.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/settings/assets.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/settings/models/model_manager.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/settings/settings.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/settings/settings_sync.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/util/json_lite.cpp"
  # 设备同步（ime-201）
  "${SUZU_REPO_ROOT}/input-core/src/sync/userdb_sync.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/sync/habits_sync.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/sync/mapping_sync.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/sync/crypto.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/sync/store.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/sync/channel.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/sync/session.cpp"
  "${SUZU_REPO_ROOT}/input-core/src/sync/service.cpp"
  "${SUZU_REPO_ROOT}/input-core/third_party/monocypher/monocypher.c")
target_link_libraries(rime_jni rime-static ${Opencc_LIBRARY}
  suzu_logic suzu_pipeline suzu_addons suzu_client)
target_include_directories(rime_jni PRIVATE
  "${CMAKE_BINARY_DIR}/librime/src"
  "${CMAKE_SOURCE_DIR}/librime/src"
  "${Opencc_INCLUDE_PATH}"
  "${SUZU_REPO_ROOT}/input-core/src"
  "${SUZU_REPO_ROOT}/input-core/include"
  "${SUZU_REPO_ROOT}/core"
  "${SUZU_REPO_ROOT}/input-core/third_party/monocypher"
)
target_compile_options(rime_jni PRIVATE "-ffile-prefix-map=${SUZU_REPO_ROOT}=.")
