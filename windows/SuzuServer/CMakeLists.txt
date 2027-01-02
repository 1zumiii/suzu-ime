option(SUZU_WIN_ENABLE_TEST_FLAGS "Enable test-only CLI flags on SuzuServer (e.g. --stall-ping)" OFF)

add_library(suzu_renderer STATIC
  src/appearance_config.cpp
  src/candidate_skin.cpp
  src/candidate_renderer.cpp
  src/candidate_renderer_appearance.cpp
  src/candidate_renderer_pixel.cpp
  src/candidate_renderer_voice.cpp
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
  src/offline_auto.cpp
  src/offline_host.cpp
  src/server_locks.cpp
  src/server_lifecycle.cpp
  src/server_util.cpp
  src/input_menu_service.cpp
  src/skin_store.cpp
  src/tray_icon.cpp
  src/tray_wiring.cpp
  src/update_check.cpp
  src/voice_host.cpp
  src/voice_process.cpp
  src/voice_recorder.cpp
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
    suzu_win_input_menu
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
    wtsapi32
    winmm
)

if(MSVC)
  target_compile_options(SuzuServer PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()

# 服务进程的小单测：输入菜单、更新提醒、缺字扫描、外观配置、候选框图片导入
add_executable(suzu_win_server_unit_tests
  tests/server_unit_tests.cpp
  src/core_queue.cpp
  src/input_menu_service.cpp
  src/tray_icon.cpp
  src/update_check.cpp
  src/default_theme.cpp
  src/glyph_scan.cpp
  src/server_lifecycle.cpp
  src/appearance_store.cpp
  src/skin_store.cpp
  src/offline_auto.cpp
  src/offline_host.cpp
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
target_link_libraries(suzu_win_server_unit_tests PRIVATE advapi32 dwrite shell32 user32 wtsapi32 suzu_win_input_menu suzu_win_pipe suzu_win_skin suzu_render_core)
if(MSVC)
  target_compile_options(suzu_win_server_unit_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_test(NAME suzu_win_server_unit_tests COMMAND suzu_win_server_unit_tests "${CMAKE_CURRENT_BINARY_DIR}/server-test-scratch")
# 自动同步真的到点启动设置程序（由测试程序自己扮演），约 20 秒，需要有网络连接
add_test(NAME suzu_win_offline_auto_test COMMAND suzu_win_server_unit_tests --offline-auto "${CMAKE_CURRENT_BINARY_DIR}/offline auto 同步")
set_tests_properties(suzu_win_offline_auto_test PROPERTIES TIMEOUT 60)

add_executable(suzu_win_server_menu_ipc_test
  tests/menu_ipc_test.cpp
)
target_compile_features(suzu_win_server_menu_ipc_test PRIVATE cxx_std_17)
target_link_libraries(suzu_win_server_menu_ipc_test
  PRIVATE
    suzu_win_pipe
    suzu_win_protocol
)
if(MSVC)
  target_compile_options(suzu_win_server_menu_ipc_test PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_dependencies(suzu_win_server_menu_ipc_test SuzuServer)
add_test(NAME suzu_win_server_menu_ipc_test COMMAND suzu_win_server_menu_ipc_test
         $<TARGET_FILE:SuzuServer> "${CMAKE_CURRENT_BINARY_DIR}/menu-ipc-scratch")
set_tests_properties(suzu_win_server_menu_ipc_test PROPERTIES TIMEOUT 60)
