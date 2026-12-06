add_library(SuzuTIP SHARED
  src/dll_main.cpp
  src/text_service.cpp
  src/suzu_tip.def
)

target_compile_features(SuzuTIP PRIVATE cxx_std_17)
target_include_directories(SuzuTIP
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(SuzuTIP
  PRIVATE
    suzu_win_pipe
    suzu_win_protocol
    ole32
    advapi32
    user32
)

if(MSVC)
  target_compile_options(SuzuTIP PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
