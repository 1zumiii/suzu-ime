# 固定版本的 librime 与 librime-lua（rime/librime 1.18.0 的 macOS 发布包，提交 1c0a468，
# 内含构建当天的 hchunhui/librime-lua master，按日期应为 6da5d6c）。1.17.0 起支持 translator/max_sentences（多条整句候选）。
# 与 Android 端 Trime 的 librime 版本一致。1.18.0 改了词库索引格式，旧版编出的 prism.bin 须重新部署。
# 取包：input-core/scripts/fetch_librime.sh
#
# 导出两个导入目标：suzu::librime、suzu::librime_lua，以及变量 SUZU_RIME_LIB_DIR（打包时复制动态库用）。

if(DEFINED ENV{IME_DEPS})
  set(_suzu_rime_default "$ENV{IME_DEPS}/librime-1.18.0/dist")
else()
  set(_suzu_rime_default "$ENV{HOME}/Dev/ime-deps/librime-1.18.0/dist")
endif()
set(SUZU_RIME_DIR "${_suzu_rime_default}" CACHE PATH "librime 1.18.0 发布包的 dist 目录")

if(NOT EXISTS "${SUZU_RIME_DIR}/include/rime_api.h")
  message(FATAL_ERROR "找不到 librime：${SUZU_RIME_DIR}\n"
                      "先运行 input-core/scripts/fetch_librime.sh，或用 -DSUZU_RIME_DIR=... 指定")
endif()

set(SUZU_RIME_LIB_DIR "${SUZU_RIME_DIR}/lib" CACHE INTERNAL "")

if(APPLE)
  set(_rime_lib "${SUZU_RIME_LIB_DIR}/librime.1.dylib")
  set(_rime_lua_lib "${SUZU_RIME_LIB_DIR}/rime-plugins/librime-lua.dylib")
  set(_rime_octagram_lib "${SUZU_RIME_LIB_DIR}/rime-plugins/librime-octagram.dylib")
else()
  message(FATAL_ERROR "目前只配置了 macOS 的 librime 发布包。Windows 在客户端开工时补上")
endif()
foreach(_f IN ITEMS "${_rime_lib}" "${_rime_lua_lib}" "${_rime_octagram_lib}")
  if(NOT EXISTS "${_f}")
    message(FATAL_ERROR "librime 发布包不完整，缺少 ${_f}")
  endif()
endforeach()

add_library(suzu::librime SHARED IMPORTED GLOBAL)
set_target_properties(suzu::librime PROPERTIES
  IMPORTED_LOCATION "${_rime_lib}"
  INTERFACE_INCLUDE_DIRECTORIES "${SUZU_RIME_DIR}/include")

# librime-lua 是 Rime 插件，同时导出全部 lua_* 符号。直接链接它：
#   1. 加载即注册 Rime 模块 "lua"（lua_translator、lua_filter 等），不依赖插件目录扫描。
#   2. rime_llm 模块里的 lua_* 在加载时就能解析，不需要 -undefined dynamic_lookup。
add_library(suzu::librime_lua SHARED IMPORTED GLOBAL)
set_target_properties(suzu::librime_lua PROPERTIES
  IMPORTED_LOCATION "${_rime_lua_lib}"
  INTERFACE_LINK_LIBRARIES suzu::librime)

add_library(suzu::librime_octagram SHARED IMPORTED GLOBAL)
set_target_properties(suzu::librime_octagram PROPERTIES
  IMPORTED_LOCATION "${_rime_octagram_lib}"
  INTERFACE_LINK_LIBRARIES suzu::librime)
