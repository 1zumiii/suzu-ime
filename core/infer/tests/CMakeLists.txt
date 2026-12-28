# 原生推理引擎的单测（不需要模型，也不需要第三方源码）：
#   cmake -G Ninja -S core/infer/tests -B tmp/infer-build && cmake --build tmp/infer-build && ctest --test-dir tmp/infer-build
cmake_minimum_required(VERSION 3.20)
if(APPLE)
  set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "")
endif()
project(suzu_infer_tests CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(MSVC)
  add_compile_options(/utf-8)
else()
  add_compile_options(-ffp-contract=off)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    add_compile_options(-march=armv8.2-a+dotprod+fp16)
  endif()
endif()
set(CORE "${CMAKE_CURRENT_SOURCE_DIR}/../..")
find_package(Threads REQUIRED)
add_executable(suzu_infer_test native_test.cpp
  ${CORE}/infer/native/engine.cpp ${CORE}/infer/native/gguf.cpp ${CORE}/infer/native/pool.cpp
  ${CORE}/infer/native/kernels.cpp ${CORE}/infer/native/kernels_scalar.cpp
  ${CORE}/infer/native/kernels_x86.cpp ${CORE}/infer/native/kernels_neon.cpp)
target_include_directories(suzu_infer_test PRIVATE ${CORE})
target_link_libraries(suzu_infer_test PRIVATE Threads::Threads)
enable_testing()
# 每种内核各跑一遍；这台机器不支持的会退回默认内核
foreach(k scalar avx2 avxvnni avx512vnni neon)
  add_test(NAME infer_${k} COMMAND suzu_infer_test "${CMAKE_CURRENT_BINARY_DIR}/scratch-${k}")
  set_tests_properties(infer_${k} PROPERTIES ENVIRONMENT
    "SUZU_KERNEL=${k};SUZU_R8_CACHE_DIR=${CMAKE_CURRENT_BINARY_DIR}/scratch-${k}/cache")
endforeach()
