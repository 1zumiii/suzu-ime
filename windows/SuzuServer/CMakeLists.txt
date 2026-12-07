option(SUZU_WIN_ENABLE_TEST_FLAGS "Enable test-only CLI flags on SuzuServer (e.g. --stall-ping)" OFF)

add_executable(SuzuServer WIN32
  src/appearance_store.cpp
  src/control_dispatcher.cpp
  src/core_bridge.cpp
  src/core_queue.cpp
  src/server_locks.cpp
  src/tray_icon.cpp
  src/main.cpp
  src/SuzuServer.rc
  ../../input-core/src/util/json_lite.cpp
  # 进程代码页设为 UTF-8：librime 按系统代码页解释路径，英文系统上的中文用户目录会崩溃
  ../../input-core/cmake/utf8_codepage.manifest
)

if(SUZU_WIN_ENABLE_TEST_FLAGS)
  target_compile_definitions(SuzuServer PRIVATE SUZU_WIN_ENABLE_TEST_FLAGS=1)
endif()

target_compile_features(SuzuServer PRIVATE cxx_std_17)
target_include_directories(SuzuServer
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../input-core/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../input-core/src"
)
target_link_libraries(SuzuServer
  PRIVATE
    suzu_win_pipe
    suzu_win_protocol
    user32
    gdi32
    advapi32
    shell32
    ole32
)

if(MSVC)
  target_compile_options(SuzuServer PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
