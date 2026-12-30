# WebDAV 同步（ime-303）的搬运流程、适配器和加入信息的解析，与 macOS 用同一份代码。
# 列在这里而不引用 input-core 的目标：那边会带上整个输入核心
set(_input_core "${CMAKE_CURRENT_SOURCE_DIR}/../../input-core")
set(_remote_bridge "${CMAKE_CURRENT_SOURCE_DIR}/../../macos/SuzuSettings/Sources/Sync")
enable_language(C)
add_library(suzu_sync_remote STATIC
  "${_remote_bridge}/RemoteBridge.cpp"
  "${_input_core}/src/sync/remote/adapters.cpp"
  "${_input_core}/src/sync/remote/webdav.cpp"
  "${_input_core}/src/sync/remote/transfer.cpp"
  "${_input_core}/src/sync/remote/probe.cpp"
  "${_input_core}/src/sync/folder_protocol.cpp"
  "${_input_core}/src/sync/folder_files.cpp"
  "${_input_core}/src/sync/space_code.cpp"
  "${_input_core}/src/sync/crypto.cpp"
  "${_input_core}/src/util/json_lite.cpp"
  "${_input_core}/third_party/monocypher/monocypher.c"
)
target_compile_features(suzu_sync_remote PUBLIC cxx_std_17)
target_include_directories(suzu_sync_remote
  PUBLIC "${_remote_bridge}" "${_input_core}/src"
  PRIVATE "${_input_core}/third_party/monocypher" "${CMAKE_CURRENT_SOURCE_DIR}/../../core")
target_link_libraries(suzu_sync_remote PUBLIC bcrypt)
if(MSVC)
  target_compile_options(suzu_sync_remote PRIVATE /utf-8 /Zc:preprocessor /EHsc)
endif()

add_library(SuzuControl SHARED
  src/control_api.cpp
  src/sync_invite.cpp
  src/remote_bridge.def
)

target_compile_features(SuzuControl PRIVATE cxx_std_17)
target_include_directories(SuzuControl
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../SuzuServer/src"
)
target_link_libraries(SuzuControl
  PRIVATE
    suzu_renderer
    suzu_sync_remote
    suzu_win_pipe
    suzu_win_protocol
)

if(MSVC)
  target_compile_options(SuzuControl PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
