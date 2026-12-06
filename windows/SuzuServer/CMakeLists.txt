add_executable(SuzuServer
  src/core_queue.cpp
  src/server_locks.cpp
  src/main.cpp
)

target_compile_features(SuzuServer PRIVATE cxx_std_17)
target_include_directories(SuzuServer
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(SuzuServer
  PRIVATE
    suzu_win_pipe
    suzu_win_protocol
    shell32
    ole32
)

if(MSVC)
  target_compile_options(SuzuServer PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
