# 第三方依赖：llama.cpp（静态链接、只用 CPU 后端）。

# 默认位置：环境变量 IME_DEPS，其次 ~/Dev/ime-deps，都没有时用仓库旁边的 rime-llm-mac-port/（旧布局）
if(DEFINED ENV{IME_DEPS})
  set(_suzu_deps_default "$ENV{IME_DEPS}")
elseif(EXISTS "$ENV{HOME}/Dev/ime-deps/llama.cpp")
  set(_suzu_deps_default "$ENV{HOME}/Dev/ime-deps")
else()
  set(_suzu_deps_default "${CMAKE_CURRENT_SOURCE_DIR}/../../rime-llm-mac-port")
endif()
set(SUZU_DEPS_ROOT "${_suzu_deps_default}" CACHE PATH "第三方源码所在目录")
set(SUZU_LLAMA_DIR "${SUZU_DEPS_ROOT}/llama.cpp" CACHE PATH "llama.cpp 源码（b11632）")

if(NOT EXISTS "${SUZU_LLAMA_DIR}/include/llama.h")
  message(FATAL_ERROR "找不到 llama.cpp：${SUZU_LLAMA_DIR}（用 -DSUZU_LLAMA_DIR=... 指定）")
endif()

# Windows 发布构建用 clang-cl：MSVC 编出的 ggml CPU 内核约慢一倍（9700X 上 PG100 打分 6 线程 7.3 对 3.8 ms，
# 打分结果逐题一致；ime-135 / ime-D10）。cl.exe 仍能编，只给出警告
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  message(WARNING "推理核心用 MSVC（cl.exe）编译时模型打分约慢一倍，发布构建请加 "
                  "-DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl")
endif()

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)      # 用 ggml 自己的线程池；OpenMP 在输入法宿主里不可控
set(GGML_METAL OFF CACHE BOOL "" FORCE)       # Suzu 用 CPU 更快（旧核心实测；M1 Pro 上 Metal 小批次慢约一倍，ime-183）
set(GGML_CUDA OFF CACHE BOOL "" FORCE)
# 硬件加速（ime-188）：Windows 发布构建编入 Vulkan 后端，供设置项 suzu_ai/hw_accel 使用（独显实测末键延迟约降一半，ime-183）。
# 编入后不自动注册（见下方 add_subdirectory 之后），只有用户打开硬件加速或设置页检测设备时才初始化 Vulkan
option(SUZU_VULKAN "编入 Vulkan 后端（硬件加速，需要 Vulkan SDK 的 glslc）" OFF)
set(GGML_VULKAN ${SUZU_VULKAN} CACHE BOOL "" FORCE)
set(GGML_BLAS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_COMMON OFF CACHE BOOL "" FORCE)
set(LLAMA_CURL OFF CACHE BOOL "" FORCE)
if(ANDROID)
  # 交叉编译不能用 -mcpu=native。基线不带 i8mm：没有 i8mm 的手机（约 2022 年以前的芯片）一运行就崩溃，
  # 而在骁龙 8 Gen 2 上实测，带 i8mm 与否打分延迟没有可见差别
  set(SUZU_ANDROID_ARM_ARCH "armv8.2-a+dotprod+fp16" CACHE STRING "Android 的指令集")
  set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
  set(GGML_CPU_ARM_ARCH "${SUZU_ANDROID_ARM_ARCH}" CACHE STRING "" FORCE)
elseif(WIN32)
  # 发给别人的 DLL 不能用 GGML_NATIVE：在 Ryzen 9700X 上会编出 AVX-512，
  # 不支持的 CPU 上小狼毫服务进程直接崩溃。基线定为 AVX2（约 2013 年后的 Intel、2015 年后的 AMD），实测慢 3% 到 6%
  set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
  set(GGML_AVX ON CACHE BOOL "" FORCE)
  set(GGML_AVX2 ON CACHE BOOL "" FORCE)
  set(GGML_FMA ON CACHE BOOL "" FORCE)
  set(GGML_F16C ON CACHE BOOL "" FORCE)
  set(GGML_AVX512 OFF CACHE BOOL "" FORCE)
elseif(APPLE)
  # 同理，-mcpu=native 换到更新的芯片上编会用上 M1 没有的指令（如 i8mm），基线定为 M1
  set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
  set(GGML_CPU_ARM_ARCH "armv8.4-a+dotprod+fp16" CACHE STRING "" FORCE)
endif()
add_subdirectory(${SUZU_LLAMA_DIR} llama EXCLUDE_FROM_ALL)
include("${CMAKE_CURRENT_LIST_DIR}/sched_single_backend.cmake")
if(APPLE OR ANDROID OR WIN32)
  include("${CMAKE_CURRENT_LIST_DIR}/apple_kv.cmake")
endif()

if(APPLE OR ANDROID)
  set(_suzu_r8_default ON)
else()
  set(_suzu_r8_default OFF)
endif()
option(SUZU_ARM_Q8_R8 "ARM DotProd 的 Q8_0 权重重排使用八列内核" ${_suzu_r8_default})
# x86：b11632 没有 Q8_0 重排。AVX-512 VNNI 内核只在这一处按该指令集编译，运行时检测到才选用，否则用 AVX2 内核，
# DLL 仍是 AVX2 基线（ime-191）
option(SUZU_X86_Q8_R8 "x86 的 Q8_0 权重重排（AVX-512 VNNI 与 AVX2 两个内核，运行时选择）" ${WIN32})
if(GGML_CPU_REPACK AND ((SUZU_ARM_Q8_R8 AND (APPLE OR ANDROID)) OR (SUZU_X86_Q8_R8 AND WIN32)))
  include("${CMAKE_CURRENT_LIST_DIR}/arm_q8_r8.cmake")
endif()

if(SUZU_VULKAN)
  # ggml 默认在第一次用后端注册表时就初始化 Vulkan（加载显卡驱动），只用 CPU 也一样。
  # 去掉 GGML_USE_VULKAN，注册表不再自动登记 Vulkan，由 core/model/gpu_backend.cpp 按需登记
  foreach(_prop COMPILE_DEFINITIONS INTERFACE_COMPILE_DEFINITIONS)
    get_target_property(_defs ggml ${_prop})
    if(_defs)
      list(REMOVE_ITEM _defs GGML_USE_VULKAN)
      set_property(TARGET ggml PROPERTY ${_prop} ${_defs})
    endif()
  endforeach()
  target_compile_definitions(ggml-vulkan INTERFACE SUZU_HAS_VULKAN=1)
  if(WIN32)
    # 没有 Vulkan 运行库的机器（虚拟机、没装显卡驱动）也要能加载核心：vulkan-1.dll 延迟加载，
    # 调用前由 gpu_backend.cpp 先确认系统里有它
    target_link_options(ggml-vulkan INTERFACE "/DELAYLOAD:vulkan-1.dll")
    target_link_libraries(ggml-vulkan INTERFACE delayimp)
  endif()
endif()

# Suzu 自研差分注意力模型（Pleroma 系列）需要改过的 gpt2 计算图：编译时用 third_party/llama.cpp/gpt2.cpp
# 替换 llama.cpp 的 src/models/gpt2.cpp，不改动依赖目录。标准 GPT-2 模型（PG200、PG100）的结果不变。
# 替换文件基于 b11632；上游原文件不是 b11632 的版本时报错，避免升级 llama.cpp 后悄悄失配。
# 第二个哈希是旧做法（直接在依赖目录里打补丁）留下的文件，同样替换
set(_suzu_gpt2_upstream "${SUZU_LLAMA_DIR}/src/models/gpt2.cpp")
set(_suzu_gpt2_suzu "${CMAKE_CURRENT_LIST_DIR}/../third_party/llama.cpp/gpt2.cpp")
file(READ "${_suzu_gpt2_upstream}" _suzu_gpt2_text)
string(REPLACE "\r\n" "\n" _suzu_gpt2_text "${_suzu_gpt2_text}")
string(SHA256 _suzu_gpt2_hash "${_suzu_gpt2_text}")
if(NOT _suzu_gpt2_hash STREQUAL "83bbefa0475a43a5c5d248e87f7bbc704c0c272188927eb5fdc9766b83ffc08f" AND
   NOT _suzu_gpt2_hash STREQUAL "a72349d486ad5e983c9314a7cc605e29f635e5a80b8dd86165c174cd9075e03f")
  message(FATAL_ERROR "llama.cpp 的 src/models/gpt2.cpp 不是 b11632 的版本（sha256 ${_suzu_gpt2_hash}），"
                      "请换回 b11632，或同步更新 core/third_party/llama.cpp/gpt2.cpp 与这里的哈希")
endif()
get_target_property(_suzu_llama_srcs llama SOURCES)
set(_suzu_gpt2_found ${_suzu_llama_srcs})
list(FILTER _suzu_gpt2_found INCLUDE REGEX "(^|[/\\\\])models[/\\\\]gpt2\\.cpp$")
list(LENGTH _suzu_gpt2_found _suzu_gpt2_n)
if(NOT _suzu_gpt2_n EQUAL 1)
  message(FATAL_ERROR "llama 目标里应恰有一个 models/gpt2.cpp，实际 ${_suzu_gpt2_n} 个")
endif()
list(FILTER _suzu_llama_srcs EXCLUDE REGEX "(^|[/\\\\])models[/\\\\]gpt2\\.cpp$")
list(APPEND _suzu_llama_srcs "${_suzu_gpt2_suzu}")
set_property(TARGET llama PROPERTY SOURCES ${_suzu_llama_srcs})
target_include_directories(llama PRIVATE "${SUZU_LLAMA_DIR}/src/models")
