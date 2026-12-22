add_executable(win_ipc_client
  win_ipc_client.cpp
)

target_compile_features(win_ipc_client PRIVATE cxx_std_17)
target_link_libraries(win_ipc_client
  PRIVATE
    suzu_win_pipe
    suzu_win_protocol
)

if(MSVC)
  target_compile_options(win_ipc_client PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_executable(win_render_test
  render_test.cpp
  ../../SuzuTIP/src/candidate_window.cpp
  ../../SuzuTIP/src/candidate_anchor.cpp
)
target_compile_features(win_render_test PRIVATE cxx_std_17)
target_compile_definitions(win_render_test PRIVATE SUZU_RENDER_TEST)
target_include_directories(win_render_test PRIVATE ../../SuzuTIP/src)
target_link_libraries(win_render_test PRIVATE suzu_win_pipe ole32 gdi32 user32)
if(MSVC)
  target_compile_options(win_render_test PRIVATE /utf-8 /EHsc /W4)
endif()
add_test(NAME win_render_async COMMAND win_render_test async)
