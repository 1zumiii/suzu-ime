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
set(GGML_METAL OFF CACHE BOOL "" FORCE)       # Suzu 用 CPU 更快（旧核心实测）
set(GGML_CUDA OFF CACHE BOOL "" FORCE)
set(GGML_VULKAN OFF CACHE BOOL "" FORCE)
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
