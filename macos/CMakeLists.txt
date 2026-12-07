# Suzu 独立 macOS 客户端（IMK 输入法 Suzu.app 与按需启动的 SuzuSettings.app）。
# 与鼠须管方案并存，不改动 core/ 与鼠须管的安装链路。
#
#   cmake -G Ninja -S macos -B tmp/build-macos
#   cmake --build tmp/build-macos
#   tmp/build-macos/Suzu.app/Contents/MacOS/Suzu --handshake
#
# 应用包 Contents/Frameworks/ 里放 libsuzu_input_core.dylib、librime.1.dylib、librime-lua.dylib，
# Contents/Helpers/ 里放按需启动的 SuzuSettings.app，Contents/SharedSupport/ 里放内置 Suzu 简体方案。
cmake_minimum_required(VERSION 3.20)
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "")
project(SuzuInput VERSION 0.2.1 LANGUAGES C CXX Swift)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(SUZU_INPUT_CORE_TESTS OFF CACHE BOOL "" FORCE)
set(SUZU_NATIVE_PIPELINE ON CACHE BOOL "原生候选流水线（ime-137）：input-core 主导按键路由与候选排序")
add_subdirectory(../input-core input-core)

set(SUZU_BUNDLE_ID "izumiii.suzu.inputmethod.Suzu" CACHE STRING "应用包 ID（TIS 要求含 .inputmethod.）")
set(SUZU_SETTINGS_BUNDLE_ID "izumiii.suzu.settings" CACHE STRING "独立设置应用包 ID")
set(SUZU_MAC_SHARED_DATA_DIR "" CACHE PATH "预备好的只读 Rime 公共数据目录（可选；留空时由 stage_shared_data.sh 组装）")
set(SUZU_RIME_CONFIG_DIR "" CACHE PATH "Suzu Rime 方案配置源目录（默认探测同级 rime-suzu）")
set(SUZU_DICT_PACK_DIR "" CACHE PATH "只读简体词库源目录（含 cn_dicts 与 rime_ice.dict.yaml，默认探测 ~/Library/Rime）")

# The Ninja Swift driver otherwise defaults to the build machine's macOS version.
set(_swift_target "${CMAKE_OSX_ARCHITECTURES}-apple-macosx${CMAKE_OSX_DEPLOYMENT_TARGET}")
set(_bridging_header "${CMAKE_CURRENT_SOURCE_DIR}/Shared/Sources/SuzuCore-Bridging-Header.h")
set(_shared_res "${CMAKE_CURRENT_SOURCE_DIR}/Shared/Resources")
set(_input_res "${CMAKE_CURRENT_SOURCE_DIR}/SuzuInput/Resources")
set(_settings_res "${CMAKE_CURRENT_SOURCE_DIR}/SuzuSettings/Resources")

# 两个应用共用的 Swift 源码
set(SUZU_SHARED_SOURCES
  Shared/Sources/AppearanceSettings.swift
  Shared/Sources/AppUpdater.swift)

set(SUZU_INPUT_SOURCES
  SuzuInput/Sources/App/main.swift
  SuzuInput/Sources/App/AccessibilityStatusReporter.swift
  SuzuInput/Sources/App/GlyphScanner.swift
  SuzuInput/Sources/App/UpdateNotifier.swift
  SuzuInput/Sources/Core/CoreBridge.swift
  SuzuInput/Sources/Input/RimeKey.swift
  SuzuInput/Sources/Input/InlineComposition.swift
  SuzuInput/Sources/Input/HostContextReader.swift
  SuzuInput/Sources/Input/SuzuInputController.swift
  SuzuInput/Sources/Input/CursorSwap.swift
  SuzuInput/Sources/UI/CandidatePanel.swift
  SuzuInput/Sources/UI/BadgeGlyph.swift)

set(SUZU_SETTINGS_SOURCES
  SuzuSettings/Sources/App/SuzuSettingsApp.swift
  SuzuSettings/Sources/App/SelfCheck.swift
  SuzuSettings/Sources/Bridge/SettingsBridge.swift
  SuzuSettings/Sources/Settings/SettingsStore.swift
  SuzuSettings/Sources/Settings/SettingsRootView.swift
  SuzuSettings/Sources/Settings/Components.swift
  SuzuSettings/Sources/Settings/AppearanceView.swift
  SuzuSettings/Sources/Settings/ParametersView.swift
  SuzuSettings/Sources/Settings/EmojiMappingView.swift
  SuzuSettings/Sources/Settings/ShortcutsView.swift
  SuzuSettings/Sources/Settings/StatusView.swift
  SuzuSettings/Sources/Models/ModelLibrary.swift
  SuzuSettings/Sources/Models/ModelStore.swift
  SuzuSettings/Sources/Models/ModelSettingsView.swift
  SuzuSettings/Sources/Migration/SquirrelMigrator.swift
  SuzuSettings/Sources/Migration/MigrationView.swift
  SuzuSettings/Sources/Setup/SetupGuideView.swift)

add_executable(SuzuInput MACOSX_BUNDLE ${SUZU_INPUT_SOURCES} ${SUZU_SHARED_SOURCES})
set_target_properties(SuzuInput PROPERTIES
  OUTPUT_NAME "Suzu"
  Swift_LANGUAGE_VERSION 6
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/SuzuInput/Info.plist.in"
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
  "$<$<COMPILE_LANGUAGE:Swift>:${_bridging_header}>")
target_link_libraries(SuzuInput PRIVATE suzu_input_core "-framework InputMethodKit" "-framework AppKit"
  "-framework Carbon" "-framework ApplicationServices" "-framework CoreText" "-framework UserNotifications")

# macOS 26 起，图标要用 Icon Composer 格式（Suzu.icon）编译成 Assets.car，
# 否则系统会把旧式图标缩小一号、垫上浅色底板。AppIcon.icns 留作没有 Assets.car 时的备用。
set(_icon_src "${_shared_res}/Suzu.icon")
set(_icon_out "${CMAKE_CURRENT_BINARY_DIR}/icon")
add_custom_command(OUTPUT "${_icon_out}/Assets.car"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${_icon_out}"
  COMMAND xcrun actool "${_icon_src}" --compile "${_icon_out}" --platform macosx
    --minimum-deployment-target ${CMAKE_OSX_DEPLOYMENT_TARGET} --app-icon Suzu
    --output-partial-info-plist "${_icon_out}/partial.plist" --output-format human-readable-text
  DEPENDS "${_icon_src}/icon.json" "${_icon_src}/Assets/suzu.png"
  COMMENT "编译应用图标 Suzu.icon")
add_custom_target(SuzuIconAssets DEPENDS "${_icon_out}/Assets.car")
add_dependencies(SuzuInput SuzuIconAssets)
set_property(TARGET SuzuInput APPEND PROPERTY LINK_DEPENDS
  "${_icon_out}/Assets.car" "${_shared_res}/AppIcon.icns" "${_input_res}/suzu_menu.pdf")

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
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SUZU_RIME_LIB_DIR}/rime-plugins/librime-octagram.dylib" "${_fw}/"
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_icon_out}/Assets.car" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_shared_res}/AppIcon.icns" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/SuzuBrand.icns"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_input_res}/suzu_menu.pdf" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/SuzuMenuBarIcon.pdf"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${_input_res}/en.lproj" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/en.lproj"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${_input_res}/zh-Hans.lproj" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/zh-Hans.lproj"
  COMMENT "复制 Suzu Input Core、librime 与图标/本地化资源到应用包")

# 独立按需启动的 SwiftUI 设置 App（打包到 Suzu.app/Contents/Helpers/SuzuSettings.app）
add_executable(SuzuSettings MACOSX_BUNDLE ${SUZU_SETTINGS_SOURCES} ${SUZU_SHARED_SOURCES})
set_target_properties(SuzuSettings PROPERTIES
  OUTPUT_NAME "SuzuSettings"
  Swift_LANGUAGE_VERSION 6
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/SuzuSettings/Info.plist.in"
  MACOSX_BUNDLE_GUI_IDENTIFIER "${SUZU_SETTINGS_BUNDLE_ID}"
  MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
  BUILD_WITH_INSTALL_RPATH ON
  INSTALL_RPATH "@executable_path/../../../../Frameworks")
target_compile_options(SuzuSettings PRIVATE
  "-target" "${_swift_target}"
  "$<$<COMPILE_LANGUAGE:Swift>:-import-objc-header>"
  "$<$<COMPILE_LANGUAGE:Swift>:${_bridging_header}>")
target_link_libraries(SuzuSettings PRIVATE suzu_input_core "-framework AppKit" "-framework SwiftUI" "-framework Carbon")
set(_model_catalog "${SUZU_REPO_ROOT}/models.json")
set(_settings_strings "${_settings_res}/zh-Hans.lproj/Localizable.strings")
set_property(TARGET SuzuSettings APPEND PROPERTY LINK_DEPENDS
  "${_model_catalog}" "${_settings_strings}" "${_icon_out}/Assets.car" "${_shared_res}/AppIcon.icns")
add_dependencies(SuzuSettings SuzuIconAssets)
add_custom_command(TARGET SuzuSettings POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -f "$<TARGET_FILE:SuzuSettings>.d"
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${_model_catalog}" "${_icon_out}/Assets.car"
    "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_shared_res}/AppIcon.icns" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/SuzuBrand.icns"
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/zh-Hans.lproj"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_settings_strings}"
    "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/zh-Hans.lproj/")

set(_helpers "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Helpers")
add_custom_target(SuzuHelpers ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory "${_helpers}"
  COMMAND ${CMAKE_COMMAND} -E rm -rf "${_helpers}/SuzuSettings.app"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_BUNDLE_DIR:SuzuSettings>" "${_helpers}/SuzuSettings.app"
  DEPENDS SuzuInput SuzuSettings
  COMMENT "复制 SuzuSettings.app 到 Suzu.app/Contents/Helpers")

# 组装内置 Suzu 简体方案（白霜/雾凇词库 + Suzu AI Lua）到 Contents/SharedSupport
set(_shared_out "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/SharedSupport")
if(SUZU_MAC_SHARED_DATA_DIR AND EXISTS "${SUZU_MAC_SHARED_DATA_DIR}/rime_ice.schema.yaml")
  add_custom_target(SuzuSharedData ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${SUZU_MAC_SHARED_DATA_DIR}" "${_shared_out}"
    DEPENDS SuzuInput
    COMMENT "复制预备的 Suzu 公共数据到应用包")
else()
  set(_cfg_dir "${SUZU_RIME_CONFIG_DIR}")
  if(NOT _cfg_dir)
    get_filename_component(_default_cfg "${SUZU_REPO_ROOT}/../rime-suzu" ABSOLUTE)
    if(EXISTS "${_default_cfg}/rime_ice.schema.yaml")
      set(_cfg_dir "${_default_cfg}")
    endif()
  endif()
  set(_dict_dir "${SUZU_DICT_PACK_DIR}")
  if(NOT _dict_dir AND EXISTS "$ENV{HOME}/Library/Rime/cn_dicts" AND EXISTS "$ENV{HOME}/Library/Rime/rime_ice.dict.yaml")
    set(_dict_dir "$ENV{HOME}/Library/Rime")
  endif()

  if(_cfg_dir AND _dict_dir)
    add_custom_target(SuzuSharedData ALL
      COMMAND ${CMAKE_COMMAND} -E env "SUZU_NATIVE_PIPELINE=$<BOOL:${SUZU_NATIVE_PIPELINE}>"
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/stage_shared_data.sh"
        "${SUZU_REPO_ROOT}" "${_cfg_dir}" "${_dict_dir}" "${_shared_out}"
      DEPENDS SuzuInput
      COMMENT "组装 Suzu 简体方案（白霜/雾凇词库 + Suzu AI Lua）到应用包 SharedSupport")
  elseif(SUZU_MAC_SHARED_DATA_DIR AND EXISTS "${SUZU_MAC_SHARED_DATA_DIR}/default.yaml")
    add_custom_target(SuzuSharedData ALL
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${SUZU_MAC_SHARED_DATA_DIR}" "${_shared_out}"
      DEPENDS SuzuInput
      COMMENT "复制 Rime 公共数据到应用包")
  else()
    message(WARNING "未找到 Suzu 简体方案源目录或词库目录，未填充 SharedSupport（可设置 SUZU_RIME_CONFIG_DIR 与 SUZU_DICT_PACK_DIR）")
  endif()
endif()

option(SUZU_MAC_FRONTEND_TESTS "构建无窗口的 macOS 前端测试" ON)
if(SUZU_MAC_FRONTEND_TESTS)
  enable_testing()
  add_executable(SuzuFrontendChecks
    Tests/FrontendChecks.swift
    SuzuInput/Sources/Core/CoreBridge.swift
    SuzuInput/Sources/Input/RimeKey.swift
    SuzuInput/Sources/Input/InlineComposition.swift
    SuzuInput/Sources/UI/CandidatePanel.swift
    SuzuInput/Sources/UI/BadgeGlyph.swift
    SuzuSettings/Sources/Migration/SquirrelMigrator.swift
    ${SUZU_SHARED_SOURCES})
  set_target_properties(SuzuFrontendChecks PROPERTIES
    Swift_LANGUAGE_VERSION 6
    BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "@executable_path/Suzu.app/Contents/Frameworks")
  target_compile_options(SuzuFrontendChecks PRIVATE
    "-target" "${_swift_target}"
    "-import-objc-header" "${_bridging_header}")
  target_link_libraries(SuzuFrontendChecks PRIVATE suzu_input_core "-framework AppKit" "-framework Carbon" "-framework CoreText")
  add_dependencies(SuzuFrontendChecks SuzuInput SuzuHelpers)
  add_test(NAME suzu_frontend_checks COMMAND SuzuFrontendChecks "${CMAKE_CURRENT_BINARY_DIR}/frontend-test")
  set_tests_properties(suzu_frontend_checks PROPERTIES TIMEOUT 20)

  add_test(NAME suzu_settings_check
    COMMAND "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Helpers/SuzuSettings.app/Contents/MacOS/SuzuSettings"
            --check-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-test")
  set_tests_properties(suzu_settings_check PROPERTIES TIMEOUT 20)
endif()
