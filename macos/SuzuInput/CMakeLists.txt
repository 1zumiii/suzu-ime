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
set(SUZU_MAC_SHARED_DATA_DIR "" CACHE PATH "构建原型所用的只读 Rime 公共数据目录")
# The Ninja Swift driver otherwise defaults to the build machine's macOS version.
set(_swift_target "${CMAKE_OSX_ARCHITECTURES}-apple-macosx${CMAKE_OSX_DEPLOYMENT_TARGET}")

add_executable(SuzuInput MACOSX_BUNDLE
  Sources/main.swift
  Sources/CoreBridge.swift
  Sources/RimeKey.swift
  Sources/InlineComposition.swift
  Sources/HostContextReader.swift
  Sources/CandidatePanel.swift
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
  "-target" "${_swift_target}"
  "$<$<COMPILE_LANGUAGE:Swift>:-import-objc-header>"
  "$<$<COMPILE_LANGUAGE:Swift>:${CMAKE_CURRENT_SOURCE_DIR}/Sources/SuzuInput-Bridging-Header.h>")
target_link_libraries(SuzuInput PRIVATE suzu_input_core "-framework InputMethodKit" "-framework AppKit"
  "-framework Carbon" "-framework ApplicationServices" "-framework CoreText")

# 把动态库放进应用包
set(_fw "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Frameworks")
add_custom_command(TARGET SuzuInput POST_BUILD
  # Ninja's legacy Swift rule writes an unused dependency sidecar in Contents/MacOS.
  COMMAND ${CMAKE_COMMAND} -E rm -f "$<TARGET_FILE:SuzuInput>.d"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${_fw}"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:suzu_input_core>" "${_fw}/"
  COMMAND ${CMAKE_COMMAND} -E create_symlink "$<TARGET_FILE_NAME:suzu_input_core>" "${_fw}/rime_llm.so"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SUZU_RIME_LIB_DIR}/librime.1.dylib" "${_fw}/"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SUZU_RIME_LIB_DIR}/rime-plugins/librime-lua.dylib" "${_fw}/"
  COMMENT "复制 Suzu Input Core 与 librime 到应用包")

if(SUZU_MAC_SHARED_DATA_DIR)
  if(NOT EXISTS "${SUZU_MAC_SHARED_DATA_DIR}/default.yaml")
    message(FATAL_ERROR "SUZU_MAC_SHARED_DATA_DIR 须包含 Rime 公共配置 default.yaml")
  endif()
  add_custom_target(SuzuSharedData ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${SUZU_MAC_SHARED_DATA_DIR}" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/SharedSupport"
    DEPENDS SuzuInput
    COMMENT "复制 Rime 公共数据到应用包")
endif()

option(SUZU_MAC_FRONTEND_TESTS "构建无窗口的 macOS 前端测试" ON)
if(SUZU_MAC_FRONTEND_TESTS)
  enable_testing()
  add_executable(SuzuFrontendChecks
    Tests/FrontendChecks.swift Sources/CoreBridge.swift Sources/RimeKey.swift Sources/InlineComposition.swift
    Sources/CandidatePanel.swift)
  set_target_properties(SuzuFrontendChecks PROPERTIES
    Swift_LANGUAGE_VERSION 6
    BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "@executable_path/Suzu.app/Contents/Frameworks")
  target_compile_options(SuzuFrontendChecks PRIVATE
    "-target" "${_swift_target}"
    "-import-objc-header" "${CMAKE_CURRENT_SOURCE_DIR}/Sources/SuzuInput-Bridging-Header.h")
  target_link_libraries(SuzuFrontendChecks PRIVATE suzu_input_core "-framework AppKit" "-framework Carbon" "-framework CoreText")
  add_dependencies(SuzuFrontendChecks SuzuInput)
  add_test(NAME suzu_frontend_checks COMMAND SuzuFrontendChecks "${CMAKE_CURRENT_BINARY_DIR}/frontend-test")
  set_tests_properties(suzu_frontend_checks PROPERTIES TIMEOUT 20)
endif()
