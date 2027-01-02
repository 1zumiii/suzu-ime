add_library(suzu_win_input_menu STATIC
  src/input_menu.cpp
)
target_compile_features(suzu_win_input_menu PUBLIC cxx_std_17)
target_include_directories(suzu_win_input_menu
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(suzu_win_input_menu
  PUBLIC
    suzu_win_protocol
  PRIVATE
    user32
)

if(MSVC)
  target_compile_options(suzu_win_input_menu PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4 $<$<COMPILE_LANGUAGE:CXX>:/Brepro>)
endif()

add_executable(suzu_win_input_menu_tests
  tests/input_menu_tests.cpp
)
target_compile_features(suzu_win_input_menu_tests PRIVATE cxx_std_17)
target_link_libraries(suzu_win_input_menu_tests
  PRIVATE
    suzu_win_input_menu
    user32
)
if(MSVC)
  target_compile_options(suzu_win_input_menu_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_test(NAME suzu_win_input_menu_tests COMMAND suzu_win_input_menu_tests)
