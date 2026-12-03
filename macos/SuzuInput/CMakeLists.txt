# Suzu 独立 macOS 客户端（IMK 输入法 Suzu.app）。与鼠须管方案并存，不改动 core/ 与鼠须管的安装链路。
#
#   cmake -G Ninja -S macos/SuzuInput -B tmp/build-macos
#   cmake --build tmp/build-macos
#   tmp/build-macos/Suzu.app/Contents/MacOS/Suzu --handshake
#
# 应用包 Contents/Frameworks/ 里放 libsuzu_input_core.dylib、librime.1.dylib、librime-lua.dylib，
# 可执行文件的 rpath 指向那里。
cmake_minimum_required(VERSION 3.20)
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "")
project(SuzuInput VERSION 0.1.0 LANGUAGES C CXX Swift)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(SUZU_INPUT_CORE_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(../../input-core input-core)

set(SUZU_BUNDLE_ID "izumiii.suzu.inputmethod.Suzu" CACHE STRING "应用包 ID（TIS 要求含 .inputmethod.）")

add_executable(SuzuInput MACOSX_BUNDLE
  Sources/main.swift
  Sources/CoreBridge.swift
  Sources/SuzuInputController.swift)
set_target_properties(SuzuInput PROPERTIES
  OUTPUT_NAME "Suzu"
  Swift_LANGUAGE_VERSION 6
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
  MACOSX_BUNDLE_GUI_IDENTIFIER "${SUZU_BUNDLE_ID}"
  MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
  BUILD_WITH_INSTALL_RPATH ON
  INSTALL_RPATH "@executable_path/../Frameworks")
# 通过 bridging header 导入 suzu_core.h（纯 C，不用 Swift 与 C++ 互操作）
# 分两项传，不用 SHELL:，否则路径里的空格会把参数拆开
target_compile_options(SuzuInput PRIVATE
  "$<$<COMPILE_LANGUAGE:Swift>:-import-objc-header>"
  "$<$<COMPILE_LANGUAGE:Swift>:${CMAKE_CURRENT_SOURCE_DIR}/Sources/SuzuInput-Bridging-Header.h>")
target_link_libraries(SuzuInput PRIVATE suzu_input_core "-framework InputMethodKit" "-framework AppKit")

# 把动态库放进应用包
set(_fw "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Frameworks")
add_custom_command(TARGET SuzuInput POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "${_fw}"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:suzu_input_core>" "${_fw}/"
  COMMAND ${CMAKE_COMMAND} -E create_symlink "$<TARGET_FILE_NAME:suzu_input_core>" "${_fw}/rime_llm.so"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SUZU_RIME_LIB_DIR}/librime.1.dylib" "${_fw}/"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SUZU_RIME_LIB_DIR}/rime-plugins/librime-lua.dylib" "${_fw}/"
  COMMENT "复制 Suzu Input Core 与 librime 到应用包")
