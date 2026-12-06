cmake_minimum_required(VERSION 3.20)
project(suzu_win_protocol LANGUAGES CXX)

add_library(suzu_win_protocol STATIC
  src/frame.cpp
  src/messages.cpp
)

target_compile_features(suzu_win_protocol PUBLIC cxx_std_17)
target_include_directories(suzu_win_protocol
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

if(MSVC)
  target_compile_options(suzu_win_protocol PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
else()
  target_compile_options(suzu_win_protocol PRIVATE -Wall -Wextra)
endif()

option(SUZU_WIN_PROTOCOL_BUILD_TESTS "Build SuzuProtocol unit tests" ON)
if(SUZU_WIN_PROTOCOL_BUILD_TESTS)
  enable_testing()
  add_executable(suzu_win_protocol_tests tests/protocol_tests.cpp)
  target_link_libraries(suzu_win_protocol_tests PRIVATE suzu_win_protocol)
  target_compile_features(suzu_win_protocol_tests PRIVATE cxx_std_17)
  if(MSVC)
    target_compile_options(suzu_win_protocol_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
  else()
    target_compile_options(suzu_win_protocol_tests PRIVATE -Wall -Wextra)
  endif()
  add_test(NAME suzu_win_protocol_tests COMMAND suzu_win_protocol_tests)
endif()
