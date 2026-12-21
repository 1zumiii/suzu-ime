# 候选框图片编解码（WIC）：设置服务导入图片，输入法读背景、挂件和边框
add_library(suzu_win_skin STATIC
  src/skin_codec.cpp
)

target_compile_features(suzu_win_skin PUBLIC cxx_std_17)
target_include_directories(suzu_win_skin
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(suzu_win_skin
  PUBLIC
    suzu_render_core
    windowscodecs
    ole32
)

if(MSVC)
  target_compile_options(suzu_win_skin PRIVATE /utf-8 /Zc:preprocessor /EHsc /W4)
endif()
