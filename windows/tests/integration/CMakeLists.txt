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
# 首键测试：服务从零启动时按键的去向，由 run_integration_tests.ps1 调用
add_executable(win_first_key_test first_key_test.cpp ../../SuzuTIP/src/ipc_session_client.cpp)
target_compile_features(win_first_key_test PRIVATE cxx_std_17)
target_include_directories(win_first_key_test PRIVATE ../../SuzuTIP/src)
target_link_libraries(win_first_key_test PRIVATE suzu_win_pipe suzu_win_protocol advapi32 user32)
if(MSVC)
  target_compile_options(win_first_key_test PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
# 不丢字测试：真实 TIP 加会丢键的宿主，由 run_integration_tests.ps1 调用
add_executable(win_strict_host_test strict_host_test.cpp)
target_compile_features(win_strict_host_test PRIVATE cxx_std_17)
target_include_directories(win_strict_host_test PRIVATE ../../SuzuTIP/src)
target_link_libraries(win_strict_host_test PRIVATE user32 ole32 uuid advapi32)
if(MSVC)
  target_compile_options(win_strict_host_test PRIVATE /utf-8 /EHsc /W3)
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
if(CMAKE_SIZEOF_VOID_P EQUAL 8)  # 渲染器只有 x64
  add_executable(win_scene_test scene_test.cpp)
  target_compile_features(win_scene_test PRIVATE cxx_std_17)
  target_include_directories(win_scene_test PRIVATE ../../SuzuServer/src)
  target_link_libraries(win_scene_test PRIVATE suzu_renderer)
  if(MSVC)
    target_compile_options(win_scene_test PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
  endif()
  add_test(NAME win_scene COMMAND win_scene_test
           "${CMAKE_CURRENT_SOURCE_DIR}/../../../core/render/themes" "${CMAKE_CURRENT_BINARY_DIR}/scene-test-scratch")
endif()
