# Suzu Input Core：跨平台输入核心，对前端只暴露 include/suzu_core.h 的窄 C ABI。
#
# 产物 suzu_input_core 是一个动态库（macOS 上为 libsuzu_input_core.dylib），里面有：
#   - C ABI 的实现（src/）
#   - 进程内推理核心 core/runtime（静态链入，含自研推理引擎）
#   - 新输入引擎的接入层（src/hollow/），桌面客户端只用它
#
# Android 不用这个动态库：它在 android/trime 里直接编译 src/mobile/ 与所需的源文件，推理在另一个进程。
#
# 不需要第三方源码。
#
# 可以单独构建，也可以被前端工程（macos/）用 add_subdirectory 引入。
cmake_minimum_required(VERSION 3.20)
if(APPLE)
  # Apple Silicon，macOS 15 起，与 macos/ 前端一致（必须在 project() 之前设置）
  set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "")
endif()
project(suzu_input_core VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(SUZU_INPUT_CORE_TESTS     "构建 ABI 冒烟测试、单元测试与熔断故障注入测试" ON)

if(SUZU_INPUT_CORE_TESTS)
  enable_testing()   # 要在引入子目录之前，否则子目录里的测试不会登记
endif()

set(SUZU_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE INTERNAL "")

# Windows：加载核心的程序把进程代码页设为 UTF-8，见 cmake/utf8_codepage.manifest
function(suzu_utf8_codepage target)
  if(MSVC)
    target_sources(${target} PRIVATE "${SUZU_REPO_ROOT}/input-core/cmake/utf8_codepage.manifest")
  endif()
endfunction()

# ---------------------------------------------------------------- 构建信息
execute_process(
  COMMAND git -C "${SUZU_REPO_ROOT}" rev-parse --short=12 HEAD
  OUTPUT_VARIABLE SUZU_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT SUZU_GIT_COMMIT)
  set(SUZU_GIT_COMMIT "unknown")
endif()
configure_file(src/build_config.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/build_config.h" @ONLY)

# ---------------------------------------------------------------- 输入核心
add_library(suzu_input_core SHARED
  src/api/c_api.cpp
  src/api/session_api.cpp
  src/api/sync_api.cpp
  src/api/offline_sync_api.cpp
  src/api/skin_api.cpp
  src/skin/skin_image.cpp
  src/sync/userdb_sync.cpp
  src/sync/habits_sync.cpp
  src/sync/mapping_sync.cpp
  src/sync/crypto.cpp
  src/sync/store.cpp
  src/sync/channel.cpp
  src/sync/packet_stream.cpp
  src/sync/pack.cpp
  src/sync/snapshot_patch.cpp
  src/sync/session.cpp
  src/sync/service.cpp
  src/sync/space_code.cpp
  src/sync/bundle.cpp
  src/sync/folder_protocol.cpp
  src/sync/folder_files.cpp
  src/sync/folder_state.cpp
  src/sync/folder_sync.cpp
  src/sync/folder_merge.cpp
  src/sync/folder_tasks.cpp
  third_party/monocypher/monocypher.c
  src/api/event_queue.cpp
  src/backend/deleted_words.cpp
  src/backend/session_common.cpp
  src/backend/snapshot_builder.cpp
  src/ai/ai_breaker.cpp
  src/ai/ctxlink_host.cpp
  src/settings/settings.cpp
  src/settings/settings_sync.cpp
  src/settings/pleroma.cpp
  src/settings/assets.cpp
  src/settings/grammar.cpp
  src/settings/installation.cpp
  src/settings/models/model_manager.cpp
  src/settings/migration/migration_manager.cpp
  src/dicts/install.cpp
  src/dicts/user_dicts.cpp
  src/dicts/dict_pack.cpp
  src/util/json_lite.cpp)
find_package(Threads REQUIRED)
target_link_libraries(suzu_input_core PRIVATE Threads::Threads)
# 设备同步（ime-201）：Monocypher 做密钥交换与加密；Windows 上随机数要链 bcrypt
target_include_directories(suzu_input_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher")
if(WIN32)
  target_link_libraries(suzu_input_core PRIVATE bcrypt)
endif()
target_include_directories(suzu_input_core
  PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_BINARY_DIR}/generated" "${SUZU_REPO_ROOT}/core")
target_compile_definitions(suzu_input_core PRIVATE SUZU_CORE_BUILDING=1)
if(MSVC)
  target_compile_options(suzu_input_core PRIVATE /utf-8 /Zc:preprocessor)
endif()
if(WIN32)
  # Windows 端沿用旧文件名 rime_llm.dll（服务与安装包按这个名字加载）
  set_target_properties(suzu_input_core PROPERTIES OUTPUT_NAME "rime_llm")
endif()
if(APPLE)
  # 只带 @loader_path，不会回头加载开发机上的依赖
  set_target_properties(suzu_input_core PROPERTIES
    INSTALL_NAME_DIR "@rpath"
    BUILD_WITH_INSTALL_NAME_DIR ON
    INSTALL_RPATH "@loader_path"
    BUILD_WITH_INSTALL_RPATH ON)
endif()

# 新输入引擎（ime-136）：会话由 core/session 处理，自己合并配置、读词典，不需要 librime
target_sources(suzu_input_core PRIVATE src/native/global_init.cpp src/native/ai_link_inproc.cpp src/ai/inproc_backend.cpp
  src/hollow/backend.cpp src/hollow/config_api.cpp src/hollow/engine.cpp src/hollow/legacy_words.cpp src/hollow/legacy_db.cpp src/hollow/level_db.cpp
  src/hollow/entry.cpp src/hollow/platform_desktop.cpp)
target_compile_definitions(suzu_input_core PRIVATE SUZU_NATIVE_PIPELINE=1)
add_subdirectory("${SUZU_REPO_ROOT}/core/pipeline" suzu_pipeline EXCLUDE_FROM_ALL)
add_subdirectory("${SUZU_REPO_ROOT}/core/addons" suzu_addons EXCLUDE_FROM_ALL)
if(NOT TARGET suzu_input)
  set(SUZU_INPUT_TESTS ${SUZU_INPUT_CORE_TESTS} CACHE BOOL "" FORCE)
endif()
add_subdirectory("${SUZU_REPO_ROOT}/core/session" suzu_session)
target_link_libraries(suzu_input_core PRIVATE suzu_pipeline suzu_addons suzu_session)

# 推理核心按 core/ 自己的 CMakeLists 构建，只取静态库
set(SUZU_BUILD_DAEMON OFF CACHE BOOL "" FORCE)
set(SUZU_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory("${SUZU_REPO_ROOT}/core" suzu_core EXCLUDE_FROM_ALL)
# 宿主上文由 src/ai/ctxlink_host.cpp 实现（经 suzu_session_set_host_context 推入）
target_link_libraries(suzu_input_core PRIVATE suzu_runtime suzu_logic)
target_compile_definitions(suzu_input_core PRIVATE SUZU_HAS_AI=1)

# 离线同步的远端存储接口与搬运流程（ime-303）：不接触密钥，也不进输入法进程，由设置程序链接
add_library(suzu_sync_remote STATIC EXCLUDE_FROM_ALL
  src/sync/remote/adapters.cpp src/sync/remote/webdav.cpp src/sync/remote/transfer.cpp src/sync/remote/probe.cpp
  src/sync/folder_protocol.cpp src/sync/folder_files.cpp src/util/json_lite.cpp)
target_include_directories(suzu_sync_remote PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" "${SUZU_REPO_ROOT}/core")
if(MSVC)
  target_compile_options(suzu_sync_remote PUBLIC /utf-8 /Zc:preprocessor)
endif()

# ---------------------------------------------------------------- 测试
if(SUZU_INPUT_CORE_TESTS)
  set(_suzu_test_rpath "${CMAKE_CURRENT_BINARY_DIR}")

  # 用纯 C（C99、pedantic）编译头文件，保证 ABI 里没有混进 C++
  add_executable(suzu_abi_smoke tests/abi_smoke.c)
  suzu_utf8_codepage(suzu_abi_smoke)
  set_target_properties(suzu_abi_smoke PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(suzu_abi_smoke PRIVATE /utf-8 /Zc:preprocessor)
  else()
    target_compile_options(suzu_abi_smoke PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()
  target_link_libraries(suzu_abi_smoke PRIVATE suzu_input_core)
  if(APPLE)
    set_target_properties(suzu_abi_smoke PROPERTIES BUILD_RPATH "${_suzu_test_rpath}")
  endif()
  add_test(NAME suzu_abi_smoke COMMAND suzu_abi_smoke)

  # 输入会话契约（ime-136）：同一份场景分别跑在参考引擎与 C ABI 上。参考引擎会注入故障核对场景确实抓得到
  set(_suzu_contract_scenarios "${CMAKE_CURRENT_SOURCE_DIR}/tests/contract/scenarios.txt")
  add_executable(suzu_contract_reference_test tests/contract/reference_test.cpp tests/contract/runner.cpp)
  add_executable(suzu_contract_abi_test tests/contract/abi_test.cpp tests/contract/runner.cpp)
  foreach(t suzu_contract_reference_test suzu_contract_abi_test)
    suzu_utf8_codepage(${t})
    target_include_directories(${t} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    if(MSVC)
      target_compile_options(${t} PRIVATE /utf-8 /Zc:preprocessor)
    endif()
  endforeach()
  add_test(NAME suzu_contract_reference_test COMMAND suzu_contract_reference_test "${_suzu_contract_scenarios}")
  # core/input 自己的单元测试与同一份场景
  if(NOT TARGET suzu_input)
    set(SUZU_INPUT_TESTS ON CACHE BOOL "" FORCE)
    add_subdirectory("${SUZU_REPO_ROOT}/core/input" "${CMAKE_CURRENT_BINARY_DIR}/core-input")
  endif()
  target_link_libraries(suzu_contract_abi_test PRIVATE suzu_input_core)
  if(APPLE)
    set_target_properties(suzu_contract_abi_test PROPERTIES BUILD_RPATH "${_suzu_test_rpath}")
  endif()
  add_test(NAME suzu_contract_hollow_abi_test
    COMMAND suzu_contract_abi_test "${_suzu_contract_scenarios}" "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/contract-hollow")
  # 新引擎经 C 接口的行为：旧用户词导入、受限输入、小黑屋、同步、重新部署
  add_executable(suzu_hollow_backend_test tests/hollow_backend_test.cpp)
  suzu_utf8_codepage(suzu_hollow_backend_test)
  target_link_libraries(suzu_hollow_backend_test PRIVATE suzu_input_core)
  if(MSVC)
    target_compile_options(suzu_hollow_backend_test PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  if(APPLE)
    set_target_properties(suzu_hollow_backend_test PROPERTIES BUILD_RPATH "${_suzu_test_rpath}")
  endif()
  add_test(NAME suzu_hollow_backend_test
    COMMAND suzu_hollow_backend_test "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/hollow 用户" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
  # 手机端的接口（src/mobile）：与安卓编译同一组源文件，推理后端换成假的，不链接推理核心
  add_executable(suzu_mobile_host_test tests/mobile_host_test.cpp
    src/mobile/host.cpp src/mobile/platform_mobile.cpp src/api/event_queue.cpp src/ai/ai_breaker.cpp src/native/global_init.cpp
    src/hollow/backend.cpp src/hollow/config_api.cpp src/hollow/engine.cpp src/hollow/legacy_words.cpp src/hollow/legacy_db.cpp src/hollow/level_db.cpp
    src/backend/session_common.cpp src/backend/deleted_words.cpp
    src/settings/installation.cpp src/settings/settings.cpp src/settings/pleroma.cpp src/settings/assets.cpp src/settings/models/model_manager.cpp
    src/sync/userdb_sync.cpp src/dicts/install.cpp src/dicts/user_dicts.cpp src/util/json_lite.cpp)
  suzu_utf8_codepage(suzu_mobile_host_test)
  target_include_directories(suzu_mobile_host_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src" "${SUZU_REPO_ROOT}/core")
  target_link_libraries(suzu_mobile_host_test PRIVATE suzu_pipeline suzu_addons suzu_session Threads::Threads)
  if(MSVC)
    target_compile_options(suzu_mobile_host_test PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  add_test(NAME suzu_mobile_host_test
    COMMAND suzu_mobile_host_test "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/mobile 用户" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
  # 误删词的查询与恢复（ime-199）
  add_executable(suzu_deleted_words_test tests/deleted_words_test.cpp)
  suzu_utf8_codepage(suzu_deleted_words_test)
  target_link_libraries(suzu_deleted_words_test PRIVATE suzu_input_core)
  if(MSVC)
    target_compile_options(suzu_deleted_words_test PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  if(APPLE)
    set_target_properties(suzu_deleted_words_test PROPERTIES BUILD_RPATH "${_suzu_test_rpath}")
  endif()
  add_test(NAME suzu_deleted_words_test
    COMMAND suzu_deleted_words_test "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/deleted-words")
  # 只读的 LevelDB 读取：样本由真正的 LevelDB 写出
  add_executable(suzu_level_db_test tests/level_db_test.cpp src/hollow/level_db.cpp)
  suzu_utf8_codepage(suzu_level_db_test)
  target_include_directories(suzu_level_db_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  if(MSVC)
    target_compile_options(suzu_level_db_test PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  add_test(NAME suzu_level_db_test
    COMMAND suzu_level_db_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/leveldb" "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/leveldb 目录")
  # 设备同步：两个进程各带一个引擎在本机回环上配对、同步（fork，只在 POSIX 上）
  if(NOT WIN32)
    add_executable(suzu_sync_rime_test tests/sync_rime_test.cpp)
    target_link_libraries(suzu_sync_rime_test PRIVATE suzu_input_core)
    if(APPLE)
      set_target_properties(suzu_sync_rime_test PROPERTIES BUILD_RPATH "${_suzu_test_rpath}")
    endif()
    add_test(NAME suzu_sync_hollow_test
      COMMAND suzu_sync_rime_test "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/sync-hollow")
  endif()
  add_executable(suzu_replay tests/replay/suzu_replay.cpp)
  suzu_utf8_codepage(suzu_replay)
  target_link_libraries(suzu_replay PRIVATE suzu_input_core)
  if(MSVC)
    target_compile_options(suzu_replay PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  if(APPLE)
    set_target_properties(suzu_replay PROPERTIES BUILD_RPATH "${_suzu_test_rpath}")
  endif()

  # 熔断器、设置读写与 JSON 的单元测试：直接编译源文件，不经过动态库
  add_executable(suzu_core_unit_tests
    tests/core_unit_tests.cpp tests/settings_describe_tests.cpp tests/shuangpin_settings_tests.cpp src/ai/ai_breaker.cpp src/util/json_lite.cpp
    src/settings/settings.cpp src/settings/pleroma.cpp src/settings/assets.cpp src/settings/grammar.cpp src/settings/models/model_manager.cpp
    src/settings/migration/migration_manager.cpp src/ai/ctxlink_host.cpp src/dicts/user_dicts.cpp src/dicts/dict_pack.cpp
    "${SUZU_REPO_ROOT}/core/lexicon/lexicon_sources.cpp"
    "${SUZU_REPO_ROOT}/core/logic/runtime_overrides.cpp")
  suzu_utf8_codepage(suzu_core_unit_tests)
  target_include_directories(suzu_core_unit_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src" "${SUZU_REPO_ROOT}/core")
  find_package(Threads REQUIRED)
  target_link_libraries(suzu_core_unit_tests PRIVATE Threads::Threads)
  if(MSVC)
    target_compile_options(suzu_core_unit_tests PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  add_test(NAME suzu_core_unit_tests
    COMMAND suzu_core_unit_tests "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/unit")
  add_test(NAME suzu_core_unit_tests_unicode
    COMMAND suzu_core_unit_tests "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/中文 用户 目录")
  # 组合推理加载前的文件校验：同体积坏词表被拒、换回后恢复、选择保留（ctest -R suzu_pleroma_load_check）
  add_test(NAME suzu_pleroma_load_check
    COMMAND suzu_core_unit_tests "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/pleroma-load" pleroma_load_check)

  # installation.yaml（同步用的设备 id）与配置备份
  add_executable(suzu_installation_test tests/installation_test.cpp src/settings/installation.cpp src/sync/userdb_sync.cpp)
  suzu_utf8_codepage(suzu_installation_test)
  target_include_directories(suzu_installation_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
  if(MSVC)
    target_compile_options(suzu_installation_test PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  add_test(NAME suzu_installation_test COMMAND suzu_installation_test "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/installation")

  # 前缀树：哈希查子节点与联想候选池共享树的缓存
  add_executable(suzu_key_pace_test tests/key_pace_test.cpp)
  suzu_utf8_codepage(suzu_key_pace_test)
  target_include_directories(suzu_key_pace_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  if(MSVC)
    target_compile_options(suzu_key_pace_test PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  add_test(NAME suzu_key_pace_test COMMAND suzu_key_pace_test)
  add_executable(suzu_prefix_tree_test tests/prefix_tree_test.cpp "${SUZU_REPO_ROOT}/core/model/prefix_tree.cpp")
  target_include_directories(suzu_prefix_tree_test PRIVATE "${SUZU_REPO_ROOT}/core")
  add_test(NAME suzu_prefix_tree_test COMMAND suzu_prefix_tree_test)
  add_executable(suzu_context_words_test tests/context_words_test.cpp "${SUZU_REPO_ROOT}/core/model/vocab.cpp")
  target_include_directories(suzu_context_words_test PRIVATE "${SUZU_REPO_ROOT}/core")
  if(MSVC)
    target_compile_options(suzu_context_words_test PRIVATE /utf-8)
  endif()
  add_test(NAME suzu_context_words_test COMMAND suzu_context_words_test "${CMAKE_CURRENT_BINARY_DIR}")
  add_executable(suzu_mixed_lattice_test tests/mixed_lattice_test.cpp)
  if(MSVC)
    target_compile_options(suzu_mixed_lattice_test PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  target_link_libraries(suzu_mixed_lattice_test PRIVATE suzu_runtime)
  add_test(NAME suzu_mixed_lattice_test COMMAND suzu_mixed_lattice_test "${CMAKE_CURRENT_BINARY_DIR}")

  # 设备同步模块单元测试（ime-201）：配置导出覆盖、词典快照、加密通道、习惯合并与服务状态机
  add_executable(suzu_sync_unit_tests
    tests/sync_unit_tests.cpp src/util/json_lite.cpp
    src/settings/settings.cpp src/settings/settings_sync.cpp
    src/sync/userdb_sync.cpp src/sync/habits_sync.cpp src/sync/mapping_sync.cpp src/sync/crypto.cpp src/sync/store.cpp src/sync/channel.cpp src/sync/packet_stream.cpp src/sync/pack.cpp src/sync/snapshot_patch.cpp src/sync/session.cpp
    src/sync/service.cpp src/hollow/legacy_words.cpp ../core/input/user_words.cpp third_party/monocypher/monocypher.c)
  suzu_utf8_codepage(suzu_sync_unit_tests)
  target_include_directories(suzu_sync_unit_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src" "${SUZU_REPO_ROOT}/core"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher")
  target_link_libraries(suzu_sync_unit_tests PRIVATE Threads::Threads)
  if(WIN32)
    target_link_libraries(suzu_sync_unit_tests PRIVATE bcrypt)
  endif()
  if(MSVC)
    target_compile_options(suzu_sync_unit_tests PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  add_test(NAME suzu_sync_unit_tests
    COMMAND suzu_sync_unit_tests "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/sync")

  # 离线同步（ime-303）：同步码、同步包、目录同步与搬运流程
  add_executable(suzu_offline_sync_test tests/offline_sync_test.cpp
    src/sync/space_code.cpp src/sync/bundle.cpp src/sync/folder_state.cpp src/sync/folder_sync.cpp src/sync/folder_merge.cpp src/sync/folder_tasks.cpp
    src/sync/habits_sync.cpp src/sync/mapping_sync.cpp src/sync/crypto.cpp src/sync/pack.cpp
    src/hollow/legacy_words.cpp ../core/input/user_words.cpp third_party/monocypher/monocypher.c)
  # 远端存储接口的通用测试：适配器接上就能跑，不联网也不需要账号
  add_executable(suzu_remote_store_test tests/remote_store_test.cpp
    tests/remote/fake_dav.cpp tests/remote/store_checks.cpp tests/remote/buggy_dav.cpp)
  foreach(t suzu_offline_sync_test suzu_remote_store_test)
    suzu_utf8_codepage(${t})
    target_include_directories(${t} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests" "${CMAKE_CURRENT_SOURCE_DIR}/include"
      "${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher")
    target_link_libraries(${t} PRIVATE suzu_sync_remote Threads::Threads)
    if(WIN32)
      target_link_libraries(${t} PRIVATE bcrypt)
    endif()
  endforeach()
  add_test(NAME suzu_offline_sync_test COMMAND suzu_offline_sync_test "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/offline 同步")
  add_test(NAME suzu_remote_store_test COMMAND suzu_remote_store_test)
  # 经 C 接口、带真的输入引擎
  add_executable(suzu_offline_sync_core_test tests/offline_sync_core_test.cpp
    src/sync/space_code.cpp src/sync/bundle.cpp src/sync/folder_protocol.cpp src/sync/crypto.cpp src/sync/pack.cpp src/util/json_lite.cpp
    third_party/monocypher/monocypher.c)
  suzu_utf8_codepage(suzu_offline_sync_core_test)
  target_include_directories(suzu_offline_sync_core_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher")
  target_link_libraries(suzu_offline_sync_core_test PRIVATE suzu_input_core)
  if(MSVC)
    target_compile_options(suzu_offline_sync_core_test PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  if(WIN32)
    target_link_libraries(suzu_offline_sync_core_test PRIVATE bcrypt)
  endif()
  if(APPLE)
    set_target_properties(suzu_offline_sync_core_test PROPERTIES BUILD_RPATH "${_suzu_test_rpath}")
  endif()
  add_test(NAME suzu_offline_sync_core_test COMMAND suzu_offline_sync_core_test "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/offline-core")

  # 候选框图片导入：去背景、像素网格还原、裁边与 SVG
  add_executable(suzu_skin_unit_tests tests/skin_unit_tests.cpp src/skin/skin_image.cpp)
  target_include_directories(suzu_skin_unit_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  if(MSVC)
    target_compile_options(suzu_skin_unit_tests PRIVATE /utf-8)
  endif()
  add_test(NAME suzu_skin_unit_tests COMMAND suzu_skin_unit_tests)

  add_executable(suzu_engine_reentry_test tests/engine_reentry_test.cpp)
  if(MSVC)
    target_compile_options(suzu_engine_reentry_test PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  target_link_libraries(suzu_engine_reentry_test PRIVATE suzu_runtime)
  add_test(NAME suzu_engine_reentry_test COMMAND suzu_engine_reentry_test)

  # 超时熔断接真实推理引擎。需要模型：环境变量 SUZU_TEST_MODEL、SUZU_TEST_VOCAB，没有时跳过
  add_executable(suzu_breaker_engine_test tests/breaker_engine_test.cpp src/ai/ai_breaker.cpp src/util/json_lite.cpp)
  suzu_utf8_codepage(suzu_breaker_engine_test)
  if(MSVC)
    target_compile_options(suzu_breaker_engine_test PRIVATE /utf-8 /Zc:preprocessor)
  endif()
  target_include_directories(suzu_breaker_engine_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(suzu_breaker_engine_test PRIVATE suzu_runtime)
  add_test(NAME suzu_breaker_engine_test
    COMMAND suzu_breaker_engine_test "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/engine")
  set_tests_properties(suzu_breaker_engine_test PROPERTIES SKIP_RETURN_CODE 77)

  if(NOT WIN32)
    # 崩溃熔断的故障注入：经过 C ABI，在子进程里制造段错误、被杀与计划内退出
    add_executable(suzu_breaker_crash_test tests/breaker_crash_test.c)
    suzu_utf8_codepage(suzu_breaker_crash_test)
    set_target_properties(suzu_breaker_crash_test PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_compile_options(suzu_breaker_crash_test PRIVATE -Wall -Wextra)
    target_link_libraries(suzu_breaker_crash_test PRIVATE suzu_input_core)
    if(APPLE)
      set_target_properties(suzu_breaker_crash_test PROPERTIES BUILD_RPATH "${_suzu_test_rpath}")
    endif()
    add_test(NAME suzu_breaker_crash_test
      COMMAND suzu_breaker_crash_test "${CMAKE_CURRENT_BINARY_DIR}/test-scratch/crash")
    set_tests_properties(suzu_breaker_crash_test PROPERTIES SKIP_RETURN_CODE 77)

    # 同步点只编入这一个测试的引擎副本，正常推理库不受影响。
    add_executable(suzu_score_admission_test
      tests/score_admission_test.cpp "${SUZU_REPO_ROOT}/core/runtime/engine.cpp")
    target_compile_definitions(suzu_score_admission_test PRIVATE
      SUZU_TEST_SCORE_ADMISSION=1)
    target_link_libraries(suzu_score_admission_test PRIVATE suzu_runtime)
    add_test(NAME suzu_score_admission_test COMMAND suzu_score_admission_test)
    set_tests_properties(suzu_score_admission_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 45)

    # 光标换词的后台打分：让位于前台、可撤销、不发补刷。需要模型，没有时跳过
    add_executable(suzu_swap_queue_test tests/swap_queue_test.cpp)
    target_link_libraries(suzu_swap_queue_test PRIVATE suzu_runtime)
    add_test(NAME suzu_swap_queue_test COMMAND suzu_swap_queue_test)
    set_tests_properties(suzu_swap_queue_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 45)
  endif()
endif()
