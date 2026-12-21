add_library(SuzuControl SHARED
  src/control_api.cpp
)

target_compile_features(SuzuControl PRIVATE cxx_std_17)
target_include_directories(SuzuControl
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../SuzuServer/src"
)
target_link_libraries(SuzuControl
  PRIVATE
    suzu_renderer
    suzu_win_pipe
    suzu_win_protocol
)

if(MSVC)
  target_compile_options(SuzuControl PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
