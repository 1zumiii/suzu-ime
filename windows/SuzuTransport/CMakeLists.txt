add_library(suzu_win_pipe STATIC
  src/pipe_endpoint.cpp
  src/pipe_client.cpp
  src/pipe_server.cpp
)

target_compile_features(suzu_win_pipe PUBLIC cxx_std_17)
target_include_directories(suzu_win_pipe
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(suzu_win_pipe
  PUBLIC
    suzu_win_protocol
  PRIVATE
    user32
    advapi32
    kernel32
)

if(MSVC)
  target_compile_options(suzu_win_pipe PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()

add_executable(suzu_win_transport_tests tests/transport_tests.cpp)
target_link_libraries(suzu_win_transport_tests PRIVATE suzu_win_pipe)
target_compile_features(suzu_win_transport_tests PRIVATE cxx_std_17)
if(MSVC)
  target_compile_options(suzu_win_transport_tests PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
add_test(NAME suzu_win_transport_tests COMMAND suzu_win_transport_tests)
