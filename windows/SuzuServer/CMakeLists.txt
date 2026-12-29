option(SUZU_WIN_ENABLE_TEST_FLAGS "Enable test-only CLI flags on SuzuServer (e.g. --stall-ping)" OFF)

add_library(suzu_renderer STATIC
  src/appearance_config.cpp
  src/candidate_skin.cpp
  src/candidate_renderer.cpp
  src/candidate_renderer_appearance.cpp
  src/candidate_window_helpers.cpp
  src/scene_library.cpp
  src/skin_geometry.cpp
  src/render_service.cpp
  ../../input-core/src/util/json_lite.cpp
)
target_compile_features(suzu_renderer PUBLIC cxx_std_17)
target_include_directories(suzu_renderer PRIVATE ../../input-core/src)
target_link_libraries(suzu_renderer PUBLIC suzu_win_pipe suzu_win_skin suzu_render_core d2d1 dwrite ole32 user32 gdi32)
if(MSVC)
  target_compile_options(suzu_renderer PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()

add_executable(SuzuServer WIN32
  src/appearance_store.cpp
  src/ble_peripheral.cpp
  src/ble_sync.cpp
  src/control_dispatcher.cpp
  src/control_maintenance.cpp
  src/core_bridge.cpp
  src/core_queue.cpp
  src/default_theme.cpp
  src/device_sync.cpp
  src/glyph_scan.cpp
  src/server_locks.cpp
  src/server_lifecycle.cpp
  src/server_util.cpp
  src/skin_store.cpp
  src/tray_icon.cpp
  src/tray_wiring.cpp
  src/update_check.cpp
  src/main.cpp
  src/SuzuServer.rc
  # 进程代码页设为 UTF-8：核心用窄字符路径，英文系统上的中文用户目录否则打不开
  ../../input-core/cmake/utf8_codepage.manifest
)

if(SUZU_WIN_ENABLE_TEST_FLAGS)
  target_compile_definitions(SuzuServer PRIVATE SUZU_WIN_ENABLE_TEST_FLAGS=1)
endif()

target_compile_features(SuzuServer PRIVATE cxx_std_17)
target_include_directories(SuzuServer
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../core"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../input-core/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../input-core/src"
)
target_link_libraries(SuzuServer
  PRIVATE
    suzu_renderer
    suzu_win_pipe
    suzu_win_protocol
    suzu_win_skin
    user32
    gdi32
    advapi32
    shell32
    dwrite
    ole32
    runtimeobject
    oleaut32
)

if(MSVC)
  target_compile_options(SuzuServer PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()

# 服务进程里与界面、管道无关的小函数：更新提醒读状态文件、缺字扫描、外观配置校验、候选框图片导入
add_executable(suzu_win_server_unit_tests
  tests/server_unit_tests.cpp
  src/update_check.cpp
  src/default_theme.cpp
  src/glyph_scan.cpp
  src/server_lifecycle.cpp
  src/appearance_store.cpp
  src/skin_store.cpp
  ../../input-core/src/util/json_lite.cpp
)
target_compile_features(suzu_win_server_unit_tests PRIVATE cxx_std_17)
target_include_directories(suzu_win_server_unit_tests
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../core"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../input-core/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../input-core/src"
)
target_link_libraries(suzu_win_server_unit_tests PRIVATE dwrite suzu_win_pipe suzu_win_skin suzu_render_core)
if(MSVC)
  target_compile_options(suzu_win_server_unit_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_test(NAME suzu_win_server_unit_tests COMMAND suzu_win_server_unit_tests "${CMAKE_CURRENT_BINARY_DIR}/server-test-scratch")
