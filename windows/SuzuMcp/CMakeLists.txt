# SuzuMcp.exe：AI 应用连接的主题 MCP 入口，见 src/main.cpp
add_executable(SuzuMcp WIN32
  src/main.cpp
  ../SuzuServer/src/server_lifecycle.cpp
)
target_compile_features(SuzuMcp PRIVATE cxx_std_17)
target_include_directories(SuzuMcp PRIVATE ../SuzuServer/src)
target_link_libraries(SuzuMcp PRIVATE suzu_win_pipe advapi32 shell32)
if(MSVC)
  target_compile_options(SuzuMcp PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
