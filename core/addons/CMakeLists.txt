# 方案工具的原生实现（原雾凇等方案的 lua_* 组件）：不依赖 librime、Lua 与推理核心，可独立单测。
# 接口见 core/pipeline/stage.h。
cmake_minimum_required(VERSION 3.20)
if(NOT TARGET suzu_addons)
  file(GLOB SUZU_ADDON_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
  add_library(suzu_addons STATIC ${SUZU_ADDON_SOURCES})
  target_include_directories(suzu_addons PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
  target_link_libraries(suzu_addons PUBLIC suzu_logic)
  target_compile_features(suzu_addons PUBLIC cxx_std_17)
  set_target_properties(suzu_addons PROPERTIES POSITION_INDEPENDENT_CODE ON)
  if(MSVC)
    target_compile_options(suzu_addons PRIVATE /utf-8)
  endif()
endif()
