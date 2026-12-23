# SuzuSetup.exe：Suzu 安装程序（NSIS）调用的助手，见 src/main.cpp
add_executable(SuzuSetup WIN32
  src/main.cpp
  src/tip_install.cpp
  src/swap_dir.cpp
  ../SuzuServer/src/server_lifecycle.cpp
  src/SuzuSetup.manifest
)
target_compile_features(SuzuSetup PRIVATE cxx_std_17)
target_include_directories(SuzuSetup PRIVATE src ../SuzuServer/src)
target_link_libraries(SuzuSetup PRIVATE suzu_win_pipe version msi shell32 advapi32 ole32 oleaut32)
if(MSVC)
  target_compile_options(SuzuSetup PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
  # 提权要求写在 src/SuzuSetup.manifest 里，不让链接器再生成一份
  target_link_options(SuzuSetup PRIVATE /MANIFESTUAC:NO)
endif()

add_executable(suzu_win_setup_unit_tests
  tests/setup_unit_tests.cpp
  src/tip_install.cpp
  src/swap_dir.cpp
)
target_compile_features(suzu_win_setup_unit_tests PRIVATE cxx_std_17)
target_include_directories(suzu_win_setup_unit_tests PRIVATE src)
target_link_libraries(suzu_win_setup_unit_tests PRIVATE version)
if(MSVC)
  target_compile_options(suzu_win_setup_unit_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_test(NAME suzu_win_setup_unit_tests COMMAND suzu_win_setup_unit_tests "${CMAKE_CURRENT_BINARY_DIR}/setup-test-scratch")
