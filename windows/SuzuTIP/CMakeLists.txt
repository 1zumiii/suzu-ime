add_library(SuzuTIP SHARED
  src/candidate_window.cpp
  src/dll_main.cpp
  src/ipc_session_client.cpp
  src/key_flow.cpp
  src/key_translator.cpp
  src/text_service.cpp
  src/suzu_tip.def
)

target_compile_features(SuzuTIP PRIVATE cxx_std_17)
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
