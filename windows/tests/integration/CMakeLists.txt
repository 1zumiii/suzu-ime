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
# 换内核测试：真实的外壳、内核、TSF 和服务，由 run_core_switch_test.ps1 调用
add_executable(win_core_switch_test core_switch_test.cpp)
target_compile_features(win_core_switch_test PRIVATE cxx_std_17)
target_include_directories(win_core_switch_test PRIVATE ../../SuzuTIP/src)
target_link_libraries(win_core_switch_test PRIVATE user32 ole32 gdi32 uuid)
set(_fakes)
foreach(kind IN ITEMS "abi=1" "fail=2" "noop=3")
  string(REPLACE "=" ";" kind "${kind}")
  list(GET kind 0 name)
  list(GET kind 1 number)
  add_library(fake_core_${name} SHARED fake_core.cpp ../../SuzuTIP/src/suzu_tip_core.def)
  target_compile_features(fake_core_${name} PRIVATE cxx_std_17)
  target_compile_definitions(fake_core_${name} PRIVATE FAKE_KIND=${number})
  target_include_directories(fake_core_${name} PRIVATE ../../SuzuTIP/src)
  target_link_libraries(fake_core_${name} PRIVATE uuid)
  list(APPEND _fakes fake_core_${name})
endforeach()
if(MSVC)
  foreach(t win_core_switch_test ${_fakes})
    target_compile_options(${t} PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
  endforeach()
endif()
add_dependencies(win_core_switch_test SuzuTIP SuzuTipCore ${_fakes})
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
