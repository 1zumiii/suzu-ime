# suzu-ime 推理核心
#
# 分层（下层不依赖上层）：
#   infer/    推理引擎：接口 infer.h 与自研的 native/
#   model/    Suzu 推理：词表、候选前缀树、上文缓存与打分（单线程，无锁）
#   lexicon/  候选生成用的词典索引与拼音切分（只依赖词表，加载后只读）
#   runtime/  调度：独占模型的工作线程、带时限的请求、结果缓存、统计与日志
#   ipc/      守护进程与客户端的线路协议
#   daemon/   Android 守护进程 suzud（监督进程 + 工作进程）
#   client/   Android 客户端：suzu_client（连接、RPC、AiBackend 实现），编进 Trime 的 libsuzu_jni.so
#   tools/    基准、对照工具与推理核心的端到端测试
#
# 不需要第三方源码。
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
option(SUZU_VULKAN          "Vulkan 推理后端（需要 Vulkan SDK）" OFF)
option(SUZU_TEST_HOOKS       "测量用：按环境变量 SUZU_SLOWDOWN 拉长每次解码（模拟低频设备）" OFF)

if(MSVC)
  # 源文件是 UTF-8（含中文注释）；MSVC 默认按系统代码页读取，会报 C4819
  add_compile_options(/utf-8)
endif()

# ---------------------------------------------------------------- 推理层
# 词表单独成库：词典索引也要用它，而词典索引不该牵进推理运行时
add_library(suzu_vocab STATIC model/vocab.cpp)
target_include_directories(suzu_vocab PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
add_library(suzu_model STATIC
  model/prefix_tree.cpp
  model/suzu_model.cpp
  model/fused_model.cpp
  model/memo_track.cpp
  infer/native/engine.cpp
  infer/native/gguf.cpp
  infer/native/pool.cpp
  infer/native/kernels.cpp
  infer/native/kernels_scalar.cpp
  infer/native/kernels_x86.cpp
  infer/native/kernels_neon.cpp
  infer/native/mapped_file.cpp
  infer/native/suzuw.cpp
  model/refiner_engine.cpp)

# ---------------------------------------------------------------- 词典索引（候选生成用；只依赖词表）
add_library(suzu_lexicon STATIC lexicon/lexicon.cpp lexicon/lexicon_sources.cpp lexicon/lexicon_typo.cpp lexicon/lexicon_predict.cpp lexicon/stand_in.cpp)
target_link_libraries(suzu_lexicon PUBLIC suzu_vocab)
target_include_directories(suzu_model PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
find_package(Threads REQUIRED)
target_link_libraries(suzu_model PUBLIC suzu_vocab Threads::Threads)
# x86 不用设指令集：各内核在函数上声明，运行时选用。arm64 的基线分别按能装 Suzu 的最低机型定
set(_suzu_infer_flags "")
if(ANDROID)
  # 不带 i8mm：没有 i8mm 的手机（约 2022 年以前的芯片）一运行就崩溃
  set(SUZU_ANDROID_ARM_ARCH "armv8.2-a+dotprod+fp16" CACHE STRING "Android 的指令集")
  list(APPEND _suzu_infer_flags "-march=${SUZU_ANDROID_ARM_ARCH}")
elseif(APPLE)
  list(APPEND _suzu_infer_flags "-march=armv8.4-a+dotprod+fp16")
endif()
if(NOT MSVC)
  # 乘加是否合并由代码写明，不让编译器自行决定：各平台的打分因此逐位相同
  list(APPEND _suzu_infer_flags "-ffp-contract=off")
endif()
set_source_files_properties(infer/native/engine.cpp infer/native/kernels.cpp infer/native/kernels_scalar.cpp
  infer/native/kernels_x86.cpp infer/native/kernels_neon.cpp model/refiner_engine.cpp
  PROPERTIES COMPILE_OPTIONS "${_suzu_infer_flags}")
if(SUZU_VULKAN)
  include(infer/vulkan/vulkan.cmake)
  suzu_add_vulkan(suzu_model)
endif()
if(SUZU_TEST_HOOKS)
  target_compile_definitions(suzu_model PRIVATE SUZU_TEST_HOOKS=1)
endif()

# ---------------------------------------------------------------- 调度层
add_library(suzu_runtime STATIC
  runtime/clock.cpp
  runtime/log.cpp
  runtime/stats.cpp
  runtime/engine.cpp
  runtime/refine_stage.cpp
  runtime/engine_refine.cpp
  runtime/cursor_swap.cpp
  runtime/engine_predict.cpp)
target_link_libraries(suzu_runtime PUBLIC suzu_model suzu_lexicon Threads::Threads)

# ---------------------------------------------------------------- 语音输入（识别后的纠错，以及录音断句与识别）
add_library(suzu_voice_correct STATIC EXCLUDE_FROM_ALL voice/text.cpp voice/pinyin_dict.cpp voice/corrector.cpp)
target_link_libraries(suzu_voice_correct PUBLIC suzu_model)
# TinyASR 的静态库，由 voice/tinyasr/build.sh 编出；不给就不构建语音识别
set(SUZU_TINYASR_LIB "" CACHE FILEPATH "libtinyasr.a")
if(SUZU_TINYASR_LIB)
  add_library(suzu_voice STATIC voice/recognizer.cpp)
  target_link_libraries(suzu_voice PUBLIC suzu_voice_correct "${SUZU_TINYASR_LIB}")
  if(WIN32)   # Rust 标准库要的系统库
    target_link_libraries(suzu_voice PUBLIC ws2_32 userenv ntdll bcrypt dbghelp)
  endif()
  # 桌面端的语音进程，用法见 voice/voice_service.cpp
  add_executable(suzu_voice_service EXCLUDE_FROM_ALL voice/voice_service.cpp)
  set_target_properties(suzu_voice_service PROPERTIES OUTPUT_NAME "suzu-voice")
  target_link_libraries(suzu_voice_service PRIVATE suzu_voice)
  if(MSVC)   # 进程代码页设为 UTF-8，中文用户目录才打得开
    target_sources(suzu_voice_service PRIVATE ../input-core/cmake/utf8_codepage.manifest)
  endif()
  if(ANDROID)
    # 语音服务在独立进程 :suzu_voice 里加载的 JNI 库
    add_library(suzu_voice_jni SHARED voice/jni_voice.cpp)
    target_link_libraries(suzu_voice_jni PRIVATE suzu_voice log)
    target_link_options(suzu_voice_jni PRIVATE -Wl,--gc-sections -Wl,--exclude-libs,ALL)
  endif()
endif()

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
  add_executable(suzu_sg_test tools/score_gen_test.cpp)
  target_link_libraries(suzu_sg_test PRIVATE suzu_model)
  add_executable(suzu_engine_test tools/engine_test.cpp tools/engine_predict_test.cpp tools/engine_refine_test.cpp)
  target_link_libraries(suzu_engine_test PRIVATE suzu_runtime)
  add_executable(suzu_parity_cases tools/parity_cases.cpp)
  target_link_libraries(suzu_parity_cases PRIVATE suzu_runtime)
  add_executable(suzu_rescore tools/rescore.cpp)
  target_link_libraries(suzu_rescore PRIVATE suzu_runtime)
  add_executable(suzu_refiner_test tools/refiner_test.cpp)
  target_link_libraries(suzu_refiner_test PRIVATE suzu_model)
  if(WIN32)
    target_link_libraries(suzu_engine_test PRIVATE psapi winmm)
  endif()
endif()
