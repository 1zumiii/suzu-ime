# 开发用诊断日志（耗时、超时、连发次数），默认关闭，发布包不开。见 src/diag_log.h。
option(SUZU_TIP_DIAG "Build SuzuTIP with developer diagnostics log (never for releases)" OFF)

# 外壳：Windows 注册的就是它，只转发，几乎不改。改了 src/dll_main.cpp、shell_service.*、core_store.*、
# core_api.h、guids.h、shell.rc 中的任何一个，都要把 src/shell_version.h 里的编号加 1，
# 由测试 suzu_win_tip_shell_version 把关。
add_library(SuzuTIP SHARED
  src/core_store.cpp
  src/dll_main.cpp
  src/shell_service.cpp
  src/shell.rc
  src/suzu_tip.def
)
target_compile_features(SuzuTIP PRIVATE cxx_std_17)
target_include_directories(SuzuTIP PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(SuzuTIP PRIVATE ole32 advapi32 user32)

add_test(NAME suzu_win_tip_shell_version
         COMMAND "${CMAKE_COMMAND}" -DDIR=${CMAKE_CURRENT_SOURCE_DIR} -P "${CMAKE_CURRENT_SOURCE_DIR}/check_shell_version.cmake")

# 内核写进日志的产品版本与提交号。提交号取最后一次改到内核源码的提交，无关提交不改变内核文件；
# 每次构建都重新核对，内容没变就不动文件，不引起重编。
add_custom_target(suzu_tip_build_info
  COMMAND "${CMAKE_COMMAND}" -DOUT=${CMAKE_CURRENT_BINARY_DIR}/gen/tip_build_info.h
          -DWINDOWS_DIR=${CMAKE_CURRENT_SOURCE_DIR}/.. -P "${CMAKE_CURRENT_SOURCE_DIR}/tip_build_info.cmake"
  BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/gen/tip_build_info.h"
  VERBATIM
)

# 内核：按键判断、写入文字、候选框和通信。外壳按 SuzuTipCore-<哈希>.dll 加载，可以热更新。
add_library(SuzuTipCore SHARED
  src/candidate_anchor.cpp
  src/candidate_ui.cpp
  src/candidate_window.cpp
  src/core_main.cpp
  src/ctrl_tap.cpp
  src/cursor_swap.cpp
  src/host_adapter.cpp
  src/input_watch.cpp
  src/ipc_session_client.cpp
  src/key_flow.cpp
  src/key_translator.cpp
  src/range_replace.cpp
  src/mode_button.cpp
  src/mode_icons.rc
  src/text_service.cpp
  src/text_service_voice.cpp
  src/voice_hold.cpp
  src/suzu_tip_core.def
)
add_dependencies(SuzuTipCore suzu_tip_build_info)
target_compile_features(SuzuTipCore PRIVATE cxx_std_17)
if(SUZU_TIP_DIAG)
  target_compile_definitions(SuzuTipCore PRIVATE SUZU_TIP_DIAG=1)
endif()
target_include_directories(SuzuTipCore
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_BINARY_DIR}/gen"
)
target_link_libraries(SuzuTipCore
  PRIVATE
    suzu_win_input_menu
    suzu_win_pipe
    suzu_win_protocol
    ole32
    oleaut32
    advapi32
    user32
    gdi32
    oleaut32
    uuid
)

if(MSVC)
  foreach(t SuzuTIP SuzuTipCore)
    target_compile_options(${t} PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4 $<$<COMPILE_LANGUAGE:CXX>:/Brepro>)
    target_link_options(${t} PRIVATE /Brepro)  # 相同源码得到相同文件：哈希不变就不触发切换
  endforeach()
endif()

add_executable(suzu_win_tip_unit_tests
  tests/tip_unit_tests.cpp
  src/core_store.cpp
  src/ctrl_tap.cpp
  src/cursor_swap.cpp
  src/host_adapter.cpp
  src/ipc_session_client.cpp
  src/key_flow.cpp
  src/key_translator.cpp
  src/voice_hold.cpp
)
target_compile_features(suzu_win_tip_unit_tests PRIVATE cxx_std_17)
target_include_directories(suzu_win_tip_unit_tests
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(suzu_win_tip_unit_tests
  PRIVATE
    suzu_win_input_menu
    suzu_win_pipe
    suzu_win_protocol
)
if(MSVC)
  target_compile_options(suzu_win_tip_unit_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_test(NAME suzu_win_tip_unit_tests COMMAND suzu_win_tip_unit_tests)

# 光标换词的替换：真实的 TSF，配一个照 Chromium 规则提交文字的宿主
add_executable(suzu_win_tip_replace_tests tests/range_replace_tests.cpp src/range_replace.cpp)
target_compile_features(suzu_win_tip_replace_tests PRIVATE cxx_std_17)
target_include_directories(suzu_win_tip_replace_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(suzu_win_tip_replace_tests PRIVATE ole32 oleaut32 user32)
if(MSVC)
  target_compile_options(suzu_win_tip_replace_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_test(NAME suzu_win_tip_replace_tests COMMAND suzu_win_tip_replace_tests)

# 由宿主自己画候选框（全屏游戏等）：真实的 TSF，核对宿主读到的候选词
add_executable(suzu_win_tip_candidate_ui_tests
  tests/candidate_ui_tests.cpp
  src/candidate_anchor.cpp
  src/candidate_ui.cpp
  src/candidate_window.cpp
)
target_compile_features(suzu_win_tip_candidate_ui_tests PRIVATE cxx_std_17)
target_include_directories(suzu_win_tip_candidate_ui_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(suzu_win_tip_candidate_ui_tests PRIVATE suzu_win_pipe suzu_win_protocol ole32 oleaut32 user32 gdi32)
if(MSVC)
  target_compile_options(suzu_win_tip_candidate_ui_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_test(NAME suzu_win_tip_candidate_ui_tests COMMAND suzu_win_tip_candidate_ui_tests)

# 外观解析与装饰几何的单测（不依赖窗口和绘制）
add_executable(suzu_win_tip_skin_tests
  tests/skin_unit_tests.cpp
  ../SuzuServer/src/appearance_config.cpp
  ../SuzuServer/src/candidate_skin.cpp
  ../SuzuServer/src/skin_geometry.cpp
)
target_compile_features(suzu_win_tip_skin_tests PRIVATE cxx_std_17)
target_include_directories(suzu_win_tip_skin_tests
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../SuzuServer/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(suzu_win_tip_skin_tests
  PRIVATE
    suzu_win_pipe
    suzu_win_skin
    suzu_render_core
    ole32
    user32
    d2d1
)
if(MSVC)
  target_compile_options(suzu_win_tip_skin_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_test(NAME suzu_win_tip_skin_tests COMMAND suzu_win_tip_skin_tests)

if(MSVC)
  add_executable(suzu_win_tip_mode_tests tests/mode_button_tests.cpp)
  target_compile_definitions(suzu_win_tip_mode_tests PRIVATE UNICODE _UNICODE)
  target_compile_features(suzu_win_tip_mode_tests PRIVATE cxx_std_17)
  target_include_directories(suzu_win_tip_mode_tests PRIVATE src)
  target_compile_options(suzu_win_tip_mode_tests PRIVATE /utf-8 /EHsc)
  target_link_libraries(suzu_win_tip_mode_tests PRIVATE ole32 oleaut32 user32 gdi32 shell32 uuid)
  add_dependencies(suzu_win_tip_mode_tests SuzuTIP SuzuTipCore)
  add_test(NAME suzu_win_tip_mode_tests COMMAND suzu_win_tip_mode_tests
           $<TARGET_FILE:SuzuTipCore> $<TARGET_FILE:SuzuTIP>)

  add_executable(suzu_win_tip_mode_state_tests tests/mode_state_tests.cpp src/mode_button.cpp)
  target_compile_features(suzu_win_tip_mode_state_tests PRIVATE cxx_std_17)
  target_include_directories(suzu_win_tip_mode_state_tests PRIVATE src)
  target_compile_options(suzu_win_tip_mode_state_tests PRIVATE /utf-8 /EHsc /W4)
  target_link_libraries(suzu_win_tip_mode_state_tests PRIVATE oleaut32 user32 uuid)
  add_test(NAME suzu_win_tip_mode_state_tests COMMAND suzu_win_tip_mode_state_tests)

  add_executable(suzu_win_tip_menu_lifecycle_tests
    tests/menu_lifecycle_tests.cpp
    src/candidate_anchor.cpp
    src/candidate_ui.cpp
    src/candidate_window.cpp
    src/ctrl_tap.cpp
    src/cursor_swap.cpp
    src/host_adapter.cpp
    src/input_watch.cpp
    src/ipc_session_client.cpp
    src/key_flow.cpp
    src/key_translator.cpp
    src/range_replace.cpp
    src/mode_button.cpp
    src/text_service.cpp
    src/text_service_voice.cpp
    src/voice_hold.cpp
  )
  add_dependencies(suzu_win_tip_menu_lifecycle_tests suzu_tip_build_info)
  target_compile_features(suzu_win_tip_menu_lifecycle_tests PRIVATE cxx_std_17)
  target_include_directories(suzu_win_tip_menu_lifecycle_tests
    PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/include"
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
      "${CMAKE_CURRENT_BINARY_DIR}/gen"
  )
  target_compile_options(suzu_win_tip_menu_lifecycle_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
  target_link_libraries(suzu_win_tip_menu_lifecycle_tests
    PRIVATE
      suzu_win_input_menu
      suzu_win_pipe
      suzu_win_protocol
      ole32
      oleaut32
      advapi32
      user32
      gdi32
      uuid
  )
  add_test(NAME suzu_win_tip_menu_lifecycle_tests COMMAND suzu_win_tip_menu_lifecycle_tests)
  set_tests_properties(suzu_win_tip_menu_lifecycle_tests PROPERTIES TIMEOUT 30)
endif()
