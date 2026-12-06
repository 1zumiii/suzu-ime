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
