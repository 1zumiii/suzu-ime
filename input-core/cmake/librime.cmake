# 固定版本的 librime 与插件（rime/librime 1.18.0，含 librime-lua 6da5d6c、librime-octagram 57d18b9）。
# 1.17.0 起支持 translator/max_sentences（多条整句候选）。1.18.0 改了词库索引格式，旧版编出的 prism.bin 须重新部署。
# 取包：
#   macOS:   input-core/scripts/fetch_librime.sh
#   Windows: input-core/scripts/fetch_librime_win.ps1
#
# 导出导入目标：suzu::librime、suzu::librime_lua、suzu::librime_octagram，
# 以及变量 SUZU_RIME_LIB_DIR 与 SUZU_RIME_RUNTIME_DLLS（打包/测试时复制动态库用）。

if(WIN32)
  if(DEFINED ENV{IME_DEPS} AND EXISTS "$ENV{IME_DEPS}/librime-1.18.0-win-x64/dist/include/rime_api.h")
    set(_suzu_rime_default "$ENV{IME_DEPS}/librime-1.18.0-win-x64/dist")
  elseif(DEFINED ENV{IME_DEPS})
    set(_suzu_rime_default "$ENV{IME_DEPS}/librime-1.18.0/dist")
  else()
    set(_suzu_rime_default "E:/Suzu/cache/ime-deps/librime-1.18.0-win-x64/dist")
  endif()
else()
  if(DEFINED ENV{IME_DEPS})
    set(_suzu_rime_default "$ENV{IME_DEPS}/librime-1.18.0/dist")
  else()
    set(_suzu_rime_default "$ENV{HOME}/Dev/ime-deps/librime-1.18.0/dist")
  endif()
endif()
set(SUZU_RIME_DIR "${_suzu_rime_default}" CACHE PATH "librime 1.18.0 发布包的 dist 目录")

if(NOT EXISTS "${SUZU_RIME_DIR}/include/rime_api.h")
  message(FATAL_ERROR "找不到 librime：${SUZU_RIME_DIR}\n"
                      "macOS 运行 input-core/scripts/fetch_librime.sh，Windows 运行 input-core/scripts/fetch_librime_win.ps1，或用 -DSUZU_RIME_DIR=... 指定")
endif()

set(SUZU_RIME_LIB_DIR "${SUZU_RIME_DIR}/lib" CACHE INTERNAL "")

if(APPLE)
  set(_rime_lib "${SUZU_RIME_LIB_DIR}/librime.1.dylib")
  set(_rime_lua_lib "${SUZU_RIME_LIB_DIR}/rime-plugins/librime-lua.dylib")
  set(_rime_octagram_lib "${SUZU_RIME_LIB_DIR}/rime-plugins/librime-octagram.dylib")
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

  set(SUZU_RIME_RUNTIME_DLLS "" CACHE INTERNAL "")
elseif(WIN32)
  set(_rime_dll "${SUZU_RIME_LIB_DIR}/rime.dll")
  set(_rime_implib "${SUZU_RIME_LIB_DIR}/rime.lib")
  foreach(_f IN ITEMS "${_rime_dll}" "${_rime_implib}")
    if(NOT EXISTS "${_f}")
      message(FATAL_ERROR "Windows librime 发布包不完整，缺少 ${_f}")
    endif()
  endforeach()

  # Windows 官方 rime-1.18.0-Windows-msvc-x64.7z 将 librime-lua（导出全部 lua_* / luaL_*）
  # 与 librime-octagram 一并编入单一 rime.dll，通过导入库 rime.lib 链接。
  add_library(suzu::librime SHARED IMPORTED GLOBAL)
  set_target_properties(suzu::librime PROPERTIES
    IMPORTED_LOCATION "${_rime_dll}"
    IMPORTED_IMPLIB "${_rime_implib}"
    INTERFACE_INCLUDE_DIRECTORIES "${SUZU_RIME_DIR}/include")

  add_library(suzu::librime_lua INTERFACE IMPORTED GLOBAL)
  set_target_properties(suzu::librime_lua PROPERTIES
    INTERFACE_LINK_LIBRARIES suzu::librime)

  add_library(suzu::librime_octagram INTERFACE IMPORTED GLOBAL)
  set_target_properties(suzu::librime_octagram PROPERTIES
    INTERFACE_LINK_LIBRARIES suzu::librime)

  set(SUZU_RIME_RUNTIME_DLLS "${_rime_dll}" CACHE INTERNAL "")
else()
  message(FATAL_ERROR "当前仅配置了 macOS 与 Windows 的 librime 发布包")
endif()
