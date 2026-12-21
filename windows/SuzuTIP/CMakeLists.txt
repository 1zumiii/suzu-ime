# 开发用诊断日志（耗时、超时、连发次数），默认关闭，发布包不开。见 src/diag_log.h。
option(SUZU_TIP_DIAG "Build SuzuTIP with developer diagnostics log (never for releases)" OFF)

add_library(SuzuTIP SHARED
  src/appearance_config.cpp
  src/candidate_skin.cpp
  src/candidate_window.cpp
  src/candidate_window_appearance.cpp
  src/candidate_window_helpers.cpp
  src/cursor_swap.cpp
  src/dll_main.cpp
  src/host_adapter.cpp
  src/ipc_session_client.cpp
  src/key_flow.cpp
  src/key_translator.cpp
  src/skin_geometry.cpp
  src/text_service.cpp
  src/suzu_tip.def
)

target_compile_features(SuzuTIP PRIVATE cxx_std_17)
if(SUZU_TIP_DIAG)
  target_compile_definitions(SuzuTIP PRIVATE SUZU_TIP_DIAG=1)
endif()
target_include_directories(SuzuTIP
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(SuzuTIP
  PRIVATE
    suzu_win_pipe
    suzu_win_protocol
    suzu_win_skin
    ole32
    advapi32
    user32
    gdi32
    d2d1
    dwrite
)

if(MSVC)
  target_compile_options(SuzuTIP PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()

add_executable(suzu_win_tip_unit_tests
  tests/tip_unit_tests.cpp
  src/cursor_swap.cpp
  src/host_adapter.cpp
  src/ipc_session_client.cpp
  src/key_flow.cpp
  src/key_translator.cpp
)
target_compile_features(suzu_win_tip_unit_tests PRIVATE cxx_std_17)
target_include_directories(suzu_win_tip_unit_tests
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(suzu_win_tip_unit_tests
  PRIVATE
    suzu_win_pipe
    suzu_win_protocol
)
if(MSVC)
  target_compile_options(suzu_win_tip_unit_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_test(NAME suzu_win_tip_unit_tests COMMAND suzu_win_tip_unit_tests)

# 外观解析与装饰几何的单测（不依赖窗口和绘制）
add_executable(suzu_win_tip_skin_tests
  tests/skin_unit_tests.cpp
  src/appearance_config.cpp
  src/candidate_skin.cpp
  src/skin_geometry.cpp
)
target_compile_features(suzu_win_tip_skin_tests PRIVATE cxx_std_17)
target_include_directories(suzu_win_tip_skin_tests
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(suzu_win_tip_skin_tests
  PRIVATE
    suzu_win_pipe
    suzu_win_skin
    ole32
    user32
    d2d1
)
if(MSVC)
  target_compile_options(suzu_win_tip_skin_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_test(NAME suzu_win_tip_skin_tests COMMAND suzu_win_tip_skin_tests)
