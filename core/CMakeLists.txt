# suzu-ime 推理核心
#
# 分层（下层不依赖上层）：
#   model/    Suzu 推理：词表、候选前缀树、llama.cpp 封装（单线程，无锁）
#   lexicon/  候选生成用的词典索引与拼音切分（只依赖词表，加载后只读）
#   runtime/  调度：独占模型的工作线程、带时限的请求、结果缓存、统计与日志
#   ipc/      守护进程与客户端的线路协议
#   daemon/   Android 守护进程 suzud（监督进程 + 工作进程）
#   client/   Android 客户端：suzu_client（连接、RPC、AiBackend 实现），编进 Trime 的 libsuzu_jni.so
#   tools/    基准、对照工具与推理核心的端到端测试
#
# 依赖的位置（默认取环境变量 IME_DEPS，其次 ~/Dev/ime-deps，见 cmake/deps.cmake）：
#   SUZU_LLAMA_DIR  llama.cpp 源码（固定在 b11632）
cmake_minimum_required(VERSION 3.20)
if(APPLE)
  # Apple Silicon，macOS 13 起（必须在 project() 之前设置）
  set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "")
endif()
project(suzu_core CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# 守护进程用到 Linux 专有的接口（accept4、/proc），只在 Android 与 Linux 上构建；macOS、Windows 默认关闭
if(UNIX AND NOT APPLE)
  set(SUZU_DAEMON_DEFAULT ON)
else()
  set(SUZU_DAEMON_DEFAULT OFF)
endif()
option(SUZU_BUILD_DAEMON     "守护进程 suzud 与客户端静态库 suzu_client（Android，也可在 Linux 上做主机构建）" ${SUZU_DAEMON_DEFAULT})
option(SUZU_BUILD_TOOLS      "基准工具与推理核心的端到端测试" OFF)
if(APPLE OR ANDROID OR WIN32)
  # Windows：x86 的 Q8_0 重排按 CPU 选内核（AVX-512 VNNI 或 AVX2，运行时检测），见 suzu_x86_q8_r8.h（ime-191）
  set(_suzu_repack_default ON)
else()
  set(_suzu_repack_default OFF)
endif()
option(SUZU_REPACK           "默认打开 llama.cpp 的 CPU 权重重排" ${_suzu_repack_default})
option(SUZU_TEST_HOOKS       "测量用：按环境变量 SUZU_SLOWDOWN 拉长每次解码（模拟低频设备）" OFF)

if(MSVC)
  # 源文件是 UTF-8（含中文注释）；MSVC 默认按系统代码页读取，会报 C4819
  add_compile_options(/utf-8)
endif()

include(cmake/deps.cmake)

# ---------------------------------------------------------------- 推理层
# 词表单独成库：词典索引也要用它，而词典索引不该牵进推理运行时
add_library(suzu_vocab STATIC model/vocab.cpp)
target_include_directories(suzu_vocab PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
add_library(suzu_model STATIC
  ${SUZU_LLAMA_DIR}/vendor/hash/sha256/sha256.c
  model/prefix_tree.cpp
  model/suzu_model.cpp
  model/fused_model.cpp
  model/gpu_backend.cpp)

# ---------------------------------------------------------------- 词典索引（候选生成用；只依赖词表）
add_library(suzu_lexicon STATIC lexicon/lexicon.cpp lexicon/lexicon_sources.cpp lexicon/lexicon_typo.cpp lexicon/lexicon_predict.cpp lexicon/stand_in.cpp)
target_link_libraries(suzu_lexicon PUBLIC suzu_vocab)
target_include_directories(suzu_model PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(suzu_model PRIVATE ${SUZU_LLAMA_DIR}/vendor/hash)
target_link_libraries(suzu_model PUBLIC llama suzu_vocab)
if(APPLE)
  target_link_libraries(suzu_model PRIVATE "-framework Accelerate")
endif()
if(GGML_CPU_REPACK AND (((APPLE OR ANDROID) AND SUZU_ARM_Q8_R8) OR (WIN32 AND SUZU_X86_Q8_R8)))
  target_compile_definitions(suzu_model PRIVATE SUZU_R8_CACHE=1)
endif()
if(SUZU_TEST_HOOKS)
  target_compile_definitions(suzu_model PRIVATE SUZU_TEST_HOOKS=1)
endif()

# ---------------------------------------------------------------- 调度层
find_package(Threads REQUIRED)
add_library(suzu_runtime STATIC
  runtime/clock.cpp
  runtime/log.cpp
  runtime/stats.cpp
  runtime/engine.cpp
  runtime/cursor_swap.cpp
  runtime/engine_predict.cpp)
target_link_libraries(suzu_runtime PUBLIC suzu_model suzu_lexicon Threads::Threads)
target_compile_definitions(suzu_runtime PRIVATE SUZU_REPACK_DEFAULT=$<BOOL:${SUZU_REPACK}>)

# ---------------------------------------------------------------- 业务层（排序、个人词对、输入记录等）
add_subdirectory(logic)

# ---------------------------------------------------------------- 守护进程与客户端
if(SUZU_BUILD_DAEMON)
  # 工作进程的公共部分：suzud（Shizuku 或 adb 以 shell 身份拉起）与应用自己的推理服务共用
  add_library(suzu_daemon_core STATIC
    daemon/options.cpp
    daemon/server.cpp
    daemon/supervisor.cpp
    daemon/status.cpp
    daemon/embedded.cpp)
  target_include_directories(suzu_daemon_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(suzu_daemon_core PUBLIC suzu_runtime)
  target_compile_definitions(suzu_daemon_core PUBLIC SUZU_REPACK_DEFAULT=$<BOOL:${SUZU_REPACK}>)
  if(ANDROID)
    target_link_libraries(suzu_daemon_core PUBLIC log)
  endif()

  add_executable(suzud daemon/main.cpp)
  target_link_libraries(suzud PRIVATE suzu_daemon_core)
  if(ANDROID)
    target_link_options(suzud PRIVATE -Wl,--gc-sections)
  endif()

  # 嵌入方式：Android 上是推理服务加载的 JNI 库 libsuzu_ai_service.so，主机上是测试用的小程序
  if(ANDROID)
    add_library(suzu_ai_service SHARED daemon/jni_service.cpp)
    target_link_libraries(suzu_ai_service PRIVATE suzu_daemon_core)
    target_link_options(suzu_ai_service PRIVATE -Wl,--gc-sections)
  else()
    add_executable(suzu_ai_embedded daemon/embedded_host.cpp)
    target_link_libraries(suzu_ai_embedded PRIVATE suzu_daemon_core)
  endif()

endif()

# 客户端静态库 suzu_client（可被别的工程单独 add_subdirectory，如 Trime 的 libsuzu_jni.so）
if(SUZU_BUILD_DAEMON)
  add_subdirectory(client)
endif()

# ---------------------------------------------------------------- 工具
if(SUZU_BUILD_TOOLS)
  add_executable(suzu_bench tools/bench_model.cpp)
  target_link_libraries(suzu_bench PRIVATE suzu_model)
  add_executable(suzu_ctx_test tools/ctx_slots_test.cpp)
  target_link_libraries(suzu_ctx_test PRIVATE suzu_model)
  target_compile_definitions(suzu_ctx_test PRIVATE SUZU_REPACK_DEFAULT=$<BOOL:${SUZU_REPACK}>)
  add_executable(suzu_sg_test tools/score_gen_test.cpp)
  target_link_libraries(suzu_sg_test PRIVATE suzu_model)
  add_executable(suzu_engine_test tools/engine_test.cpp tools/engine_predict_test.cpp)
  target_link_libraries(suzu_engine_test PRIVATE suzu_runtime)
  add_executable(suzu_parity_cases tools/parity_cases.cpp)
  target_link_libraries(suzu_parity_cases PRIVATE suzu_runtime)
  add_executable(suzu_rescore tools/rescore.cpp)
  target_link_libraries(suzu_rescore PRIVATE suzu_runtime)
  if(WIN32)
    target_link_libraries(suzu_engine_test PRIVATE psapi)
  endif()
endif()
