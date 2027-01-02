# Suzu 独立 macOS 客户端（IMK 输入法 Suzu.app 与按需启动的 SuzuSettings.app）。
# 与鼠须管方案并存，不改动 core/ 与鼠须管的安装链路。
#
#   cmake -G Ninja -S macos -B tmp/build-macos
#   cmake --build tmp/build-macos
#   tmp/build-macos/Suzu.app/Contents/MacOS/Suzu --handshake
#
# 主程序 Suzu 只是外壳（Shell/）。Contents/Frameworks/ 里放前端 SuzuFrontend_<标识>.dylib 和 libsuzu_input_core.dylib，
# Contents/Helpers/ 里放按需启动的 SuzuSettings.app 和设置启动器，Contents/SharedSupport/ 里放内置 Suzu 简体方案。
cmake_minimum_required(VERSION 3.20)
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "")
project(SuzuInput VERSION 4.2.0 LANGUAGES C CXX OBJC Swift)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# 语音输入的识别引擎用 Rust 编译，没有 Rust 时不带语音输入，其余照常
find_program(SUZU_RUSTUP rustup HINTS "$ENV{HOME}/.cargo/bin" /opt/homebrew/bin)
option(SUZU_MAC_VOICE "带上语音输入" ON)
if(SUZU_MAC_VOICE AND SUZU_RUSTUP)
  set(_asr_work "${CMAKE_CURRENT_BINARY_DIR}/voice")
  set(_asr_dir "${CMAKE_CURRENT_SOURCE_DIR}/../core/voice/tinyasr")
  set(SUZU_TINYASR_LIB "${_asr_work}/libtinyasr.a" CACHE FILEPATH "libtinyasr.a" FORCE)
  file(MAKE_DIRECTORY "${_asr_work}/src")
  add_custom_command(OUTPUT "${SUZU_TINYASR_LIB}"
    COMMAND ${CMAKE_COMMAND} -E env "MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}" "${_asr_dir}/build.sh" "${_asr_work}/src" aarch64-apple-darwin
    COMMAND ${CMAKE_COMMAND} -E copy "${_asr_work}/src/tinyasr/target/aarch64-apple-darwin/release/libtinyasr.a" "${SUZU_TINYASR_LIB}"
    DEPENDS "${_asr_dir}/build.sh" "${_asr_dir}/suzu.patch"
    COMMENT "编译语音识别引擎 TinyASR" VERBATIM)
  add_custom_target(suzu_tinyasr DEPENDS "${SUZU_TINYASR_LIB}")
else()
  message(WARNING "没有 Rust（rustup），这次构建不带语音输入")
  set(SUZU_TINYASR_LIB "" CACHE FILEPATH "libtinyasr.a" FORCE)
endif()

set(SUZU_INPUT_CORE_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(../input-core input-core)
add_subdirectory(../core/render suzu_render_core)

set(SUZU_BUNDLE_ID "izumiii.suzu.inputmethod.Suzu" CACHE STRING "应用包 ID（TIS 要求含 .inputmethod.）")
set(SUZU_SETTINGS_BUNDLE_ID "izumiii.suzu.settings" CACHE STRING "独立设置应用包 ID")
set(SUZU_MAC_SHARED_DATA_DIR "" CACHE PATH "预备好的只读公共数据目录（可选；留空时由 stage_shared_data.sh 组装）")
set(SUZU_RIME_CONFIG_DIR "" CACHE PATH "rime-suzu 仓库（默认同级 rime-suzu）；打包导出 android/trime/rime-suzu.ref 固定的提交")
set(SUZU_DICT_PACK_DIR "frost" CACHE STRING "词库：frost（按 dicts.json 下载并核对白霜包，默认）或含 cn_dicts 与 rime_ice.dict.yaml 的目录（开发用）")

# The Ninja Swift driver otherwise defaults to the build machine's macOS version.
set(_swift_target "${CMAKE_OSX_ARCHITECTURES}-apple-macosx${CMAKE_OSX_DEPLOYMENT_TARGET}")
set(_bridging_header "${CMAKE_CURRENT_SOURCE_DIR}/Shared/Sources/SuzuCore-Bridging-Header.h")
set(_settings_bridging_header "${CMAKE_CURRENT_SOURCE_DIR}/SuzuSettings/Sources/Sync/SuzuSettings-Bridging-Header.h")
set(_shared_res "${CMAKE_CURRENT_SOURCE_DIR}/Shared/Resources")
set(_input_res "${CMAKE_CURRENT_SOURCE_DIR}/SuzuInput/Resources")
set(_settings_res "${CMAKE_CURRENT_SOURCE_DIR}/SuzuSettings/Resources")

# 核心令牌的占位值。构建最后由 stamp_build_identity.sh 换成内容摘要，版本目录名用它。
# 前端 ABI 号：输入法前端与核心、方案数据之间的约定有不兼容改动时加 1，升级时就不在进程内换核心，改为结束进程。
string(REPLACE "." "_" SUZU_CORE_TOKEN "${PROJECT_VERSION}")
set(SUZU_FRONTEND_ABI 2 CACHE STRING "输入法前端 ABI 号")

# 两个应用共用的 Swift 源码
set(SUZU_SHARED_SOURCES
  Shared/Sources/AppearanceSettings.swift
  Shared/Sources/BasicStyle.swift
  Shared/Sources/PanelBorder.swift
  Shared/Sources/SkinImages.swift
  Shared/Sources/SkinBackground.swift
  Shared/Sources/SkinFrame.swift
  Shared/Sources/BadgeGlyph.swift
  Shared/Sources/SceneThemes.swift
  Shared/Sources/SceneRenderer.swift
  Shared/Sources/SceneHeadroom.swift
  Shared/Sources/CandidateLayout.swift
  Shared/Sources/PixelText.swift
  Shared/Sources/TextStyles.swift
  Shared/Sources/CandidateSurface.swift
  Shared/Sources/CalmMotion.swift
  Shared/Sources/LoneModifier.swift
  Shared/Sources/AppUpdater.swift
  Shared/Sources/ReleaseMirror.swift
  Shared/Sources/NetworkRoutes.swift
  Shared/Sources/MacInputFeatures.swift
  Shared/Sources/VoiceFiles.swift
  Shared/Sources/UserDictControlIPC.swift
  Shared/Sources/OfflineAuto.swift
  Shared/Sources/DefaultTheme.swift)

set(SUZU_FRONTEND_SOURCES
  SuzuInput/Sources/App/Frontend.swift
  SuzuInput/Sources/App/Subscriptions.swift
  SuzuInput/Sources/App/AccessibilityStatusReporter.swift
  SuzuInput/Sources/App/GlyphScanner.swift
  SuzuInput/Sources/App/UpdateNotifier.swift
  SuzuInput/Sources/App/CoreSwap.swift
  SuzuInput/Sources/App/DeviceSync.swift
  SuzuInput/Sources/App/SyncHandle.swift
  SuzuInput/Sources/App/OfflineHost.swift
  SuzuInput/Sources/App/OfflineAutoSync.swift
  SuzuInput/Sources/App/SyncBluetooth.swift
  SuzuInput/Sources/App/SyncLink.swift
  SuzuInput/Sources/App/SyncMacFinder.swift
  SuzuInput/Sources/App/Maintenance.swift
  SuzuInput/Sources/App/RunningBundle.swift
  SuzuInput/Sources/Core/CoreBridge.swift
  SuzuInput/Sources/Core/CoreRuntime.swift
  SuzuInput/Sources/Core/SuzuCoreApi.c
  SuzuInput/Sources/Input/RimeKey.swift
  SuzuInput/Sources/Input/InlineComposition.swift
  SuzuInput/Sources/Input/InlineDiag.swift
  SuzuInput/Sources/Input/HostContextReader.swift
  SuzuInput/Sources/Input/HostTextEstimate.swift
  SuzuInput/Sources/Input/SuzuInputController.swift
  SuzuInput/Sources/Input/SuzuInputController+Menu.swift
  SuzuInput/Sources/Input/SchemaSettingsCache.swift
  SuzuInput/Sources/Input/SwapActions.swift
  SuzuInput/Sources/Input/InputActivity.swift
  SuzuInput/Sources/Input/KeyLag.swift
  SuzuInput/Sources/Input/FocusHint.swift
  SuzuInput/Sources/Input/EnglishIdleTimer.swift
  SuzuInput/Sources/Input/PanelAnchor.swift
  SuzuInput/Sources/Input/SuzuInputController+FocusHint.swift
  SuzuInput/Sources/Input/RefusedKey.swift
  SuzuInput/Sources/Input/SuzuInputController+Refused.swift
  SuzuInput/Sources/Input/CaretTracker.swift
  SuzuInput/Sources/Input/CursorSwap.swift
  SuzuInput/Sources/Input/SuzuInputController+Voice.swift
  SuzuInput/Sources/Voice/VoiceTrigger.swift
  SuzuInput/Sources/Voice/VoiceRecorder.swift
  SuzuInput/Sources/Voice/VoiceProcess.swift
  SuzuInput/Sources/Voice/VoiceBar.swift
  SuzuInput/Sources/Voice/VoiceInput.swift
  SuzuInput/Sources/UI/CandidatePanel.swift
  SuzuInput/Sources/UI/MenuBarIcon.swift
  SuzuInput/Sources/UI/PanelClickArea.swift)

# 离线同步里不含界面的部分，设置程序与测试共用
set(SUZU_OFFLINE_SOURCES
  SuzuSettings/Sources/Sync/RemoteAddress.swift
  SuzuSettings/Sources/Sync/RemoteHTTP.swift
  SuzuSettings/Sources/Sync/RemoteService.swift
  SuzuSettings/Sources/Sync/OfflineCore.swift
  SuzuSettings/Sources/Sync/OfflineOffer.swift
  SuzuSettings/Sources/Sync/OfflineState.swift
  SuzuSettings/Sources/Sync/OfflineTransport.swift
  SuzuSettings/Sources/Sync/OfflineStore.swift)

set(SUZU_SETTINGS_SOURCES
  Shared/Sources/UpdateHandoff.swift
  SuzuSettings/Sources/App/SuzuSettingsApp.swift
  SuzuSettings/Sources/App/SelfCheck.swift
  SuzuSettings/Sources/App/ThemeKitSelfCheck.swift
  SuzuSettings/Sources/App/ReleaseNotesImageCheck.swift
  SuzuSettings/Sources/App/SkinSelfCheck.swift
  SuzuSettings/Sources/App/SceneSelfCheck.swift
  SuzuSettings/Sources/App/SceneSelfCheck+Boards.swift
  SuzuSettings/Sources/App/SceneSelfCheck+Groups.swift
  SuzuSettings/Sources/App/SceneSelfCheck+Styles.swift
  SuzuSettings/Sources/App/SceneSelfCheck+Packages.swift
  SuzuSettings/Sources/App/SceneSelfCheck+Rebuild.swift
  SuzuSettings/Sources/App/SceneSelfCheck+Parts.swift
  SuzuSettings/Sources/App/SceneSelfCheck+Textures.swift
  SuzuSettings/Sources/App/SceneSelfCheck+States.swift
  SuzuSettings/Sources/App/InspectorLayoutCheck.swift
  SuzuSettings/Sources/Bridge/SettingsBridge.swift
  SuzuSettings/Sources/Settings/SettingsStore.swift
  SuzuSettings/Sources/Settings/SettingsBackup.swift
  SuzuSettings/Sources/Settings/SettingsRootView.swift
  SuzuSettings/Sources/Settings/DotWipe.swift
  SuzuSettings/Sources/Settings/ApertureWipe.swift
  SuzuSettings/Sources/Settings/PageFont.swift
  SuzuSettings/Sources/Settings/SlimScroller.swift
  SuzuSettings/Sources/Settings/ReleaseNotes.swift
  SuzuSettings/Sources/Settings/ReleaseNotesImages.swift
  SuzuSettings/Sources/Settings/Components.swift
  SuzuSettings/Sources/Settings/NumberScrub.swift
  SuzuSettings/Sources/Settings/SettingsFormStyle.swift
  SuzuSettings/Sources/Settings/AppearanceView.swift
  SuzuSettings/Sources/Studio/SceneJSON.swift
  SuzuSettings/Sources/Studio/AppearanceCore.swift
  SuzuSettings/Sources/Studio/SceneDocument.swift
  SuzuSettings/Sources/Studio/StrokeEditor.swift
  SuzuSettings/Sources/Studio/SceneStudio+Drafts.swift
  SuzuSettings/Sources/Studio/SceneMenu.swift
  SuzuSettings/Sources/Studio/ScenePackage.swift
  SuzuSettings/Sources/Studio/SceneStudio.swift
  SuzuSettings/Sources/Studio/SceneStudio+Material.swift
  SuzuSettings/Sources/Studio/SceneStudio+Motion.swift
  SuzuSettings/Sources/Studio/SceneStudio+Refraction.swift
  SuzuSettings/Sources/Studio/SceneStudio+Surroundings.swift
  SuzuSettings/Sources/Studio/SceneStudio+DynamicRange.swift
  SuzuSettings/Sources/Studio/SceneStudio+Particles.swift
  SuzuSettings/Sources/Studio/CanvasModel.swift
  SuzuSettings/Sources/Studio/SurfacePreview.swift
  SuzuSettings/Sources/Studio/StudioCanvas.swift
  SuzuSettings/Sources/Studio/StudioView.swift
  SuzuSettings/Sources/Studio/StudioTopBar.swift
  SuzuSettings/Sources/Studio/StudioOutliner.swift
  SuzuSettings/Sources/Studio/StudioOutliner+Parts.swift
  SuzuSettings/Sources/Studio/SceneStudio+Groups.swift
  SuzuSettings/Sources/Studio/StudioVectorRows.swift
  SuzuSettings/Sources/Studio/StudioCards.swift
  SuzuSettings/Sources/Studio/ColorSwatch.swift
  SuzuSettings/Sources/Studio/StudioInspector.swift
  SuzuSettings/Sources/Studio/StudioRows.swift
  SuzuSettings/Sources/Studio/StudioNodes.swift
  SuzuSettings/Sources/Studio/SceneStudio+Effects.swift
  SuzuSettings/Sources/Studio/SceneStudio+Texts.swift
  SuzuSettings/Sources/Studio/RampEditor.swift
  SuzuSettings/Sources/Studio/NodeRows.swift
  SuzuSettings/Sources/Studio/InspectorActions.swift
  SuzuSettings/Sources/Studio/MaterialRows.swift
  SuzuSettings/Sources/Studio/StudioInspector+Scene.swift
  SuzuSettings/Sources/Studio/StudioInspector+Parts.swift
  SuzuSettings/Sources/Studio/StudioInspector+States.swift
  SuzuSettings/Sources/Studio/StudioInspector+Particles.swift
  SuzuSettings/Sources/Studio/StateMachineView.swift
  SuzuSettings/Sources/Studio/SceneStudio+States.swift
  SuzuSettings/Sources/Studio/SceneStudio+Parts.swift
  SuzuSettings/Sources/Studio/SpriteArt.swift
  SuzuSettings/Sources/Studio/StudioPanel.swift
  SuzuSettings/Sources/ThemeKit/ThemeWorkshop.swift
  SuzuSettings/Sources/ThemeKit/ThemeHistory.swift
  SuzuSettings/Sources/ThemeKit/ThemePreview.swift
  SuzuSettings/Sources/ThemeKit/ThemeAnimation.swift
  SuzuSettings/Sources/ThemeKit/ThemeCommand.swift
  SuzuSettings/Sources/ThemeKit/ThemeImport.swift
  SuzuSettings/Sources/ThemeKit/ThemeService.swift
  SuzuSettings/Sources/ThemeKit/ThemeGuide.swift
  SuzuSettings/Sources/ThemeKit/AIConnect.swift
  SuzuSettings/Sources/ThemeKit/AIConnectSheet.swift
  SuzuSettings/Sources/Settings/SkinImport.swift
  SuzuSettings/Sources/Settings/SkinStore.swift
  SuzuSettings/Sources/Settings/ThemeArchive.swift
  SuzuSettings/Sources/Settings/DefaultThemeInstall.swift
  SuzuSettings/Sources/Settings/ThemeLibraryStore.swift
  SuzuSettings/Sources/Settings/ThemeAutosave.swift
  SuzuSettings/Sources/Settings/ThemeFolderWatch.swift
  SuzuSettings/Sources/Settings/ThemeVerification.swift
  SuzuSettings/Sources/Settings/GalleryView.swift
  SuzuSettings/Sources/Settings/GalleryOnlineStore.swift
  SuzuSettings/Sources/Settings/GalleryOnlineView.swift
  SuzuSettings/Sources/Settings/GallerySelfTest.swift
  SuzuSettings/Sources/Settings/GalleryCardPrep.swift
  SuzuSettings/Sources/Settings/GalleryOrdering.swift
  SuzuSettings/Sources/Settings/GalleryRefresh.swift
  SuzuSettings/Sources/Settings/GalleryMiniPreview.swift
  SuzuSettings/Sources/Settings/AppToast.swift
  SuzuSettings/Sources/Settings/SkinSections.swift
  SuzuSettings/Sources/Settings/FrameSection.swift
  SuzuSettings/Sources/Settings/ParametersView.swift
  SuzuSettings/Sources/Settings/ShuangpinRow.swift
  SuzuSettings/Sources/Settings/EmojiMappingView.swift
  SuzuSettings/Sources/Settings/PersonalWordsView.swift
  SuzuSettings/Sources/Settings/LearnedWordsStore.swift
  SuzuSettings/Sources/Settings/LearnedWordsSheet.swift
  SuzuSettings/Sources/Settings/LearnedHeatmap.swift
  SuzuSettings/Sources/Settings/FormulaWorkshopView.swift
  SuzuSettings/Sources/Dicts/DictStore.swift
  SuzuSettings/Sources/Dicts/DictsView.swift
  SuzuSettings/Sources/Dicts/DeletedWordsSheet.swift
  SuzuSettings/Sources/Settings/ShortcutsView.swift
  SuzuSettings/Sources/Models/VoiceStore.swift
  SuzuSettings/Sources/Models/VoiceModelCard.swift
  SuzuSettings/Sources/Models/VoiceKeyRow.swift
  SuzuSettings/Sources/Settings/StatusView.swift
  SuzuSettings/Sources/Settings/AboutView.swift
  SuzuSettings/Sources/Settings/PairSheet.swift
  SuzuSettings/Sources/Settings/SyncView.swift
  SuzuSettings/Sources/Sync/OfflineSection.swift
  SuzuSettings/Sources/Sync/OfflineSetupSheet.swift
  SuzuSettings/Sources/App/OfflinePreview.swift
  SuzuSettings/Sources/Models/ModelLibrary.swift
  SuzuSettings/Sources/Models/RangeDownloader.swift
  SuzuSettings/Sources/Models/ModelStore.swift
  SuzuSettings/Sources/Models/ModelSettingsView.swift
  SuzuSettings/Sources/Models/HenosisCelestialArt.swift
  SuzuSettings/Sources/Models/HenosisCardView.swift
  SuzuSettings/Sources/Models/InferenceModeBar.swift
  SuzuSettings/Sources/Models/PleromaView.swift
  SuzuSettings/Sources/Models/StarDots.swift
  SuzuSettings/Sources/Models/PleromaDownloads.swift
  SuzuSettings/Sources/Migration/SquirrelMigrator.swift
  SuzuSettings/Sources/Migration/MigrationView.swift
  SuzuSettings/Sources/Setup/SetupGuideView.swift
  SuzuSettings/Sources/Setup/FeatureSpotlight.swift
  SuzuSettings/Sources/Setup/PhanesShowcase.swift
  Shared/Sources/FeatureSpotlightRecord.swift)

set(_core_include "${CMAKE_CURRENT_SOURCE_DIR}/../input-core/include")
set(_render_include "${CMAKE_CURRENT_SOURCE_DIR}/../core/render/include")
include(cmake_frontend_identity.cmake)

# 外壳：向系统登记输入法、转发回调、更换前端。改动后升级要重启进程，尽量不动
add_executable(SuzuInput MACOSX_BUNDLE Shell/main.m Shell/FrontendHost.m Shell/SuzuInputController.m)
set_target_properties(SuzuInput PROPERTIES
  OUTPUT_NAME "Suzu"
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/SuzuInput/Info.plist.in"
  MACOSX_BUNDLE_GUI_IDENTIFIER "${SUZU_BUNDLE_ID}"
  MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
target_compile_options(SuzuInput PRIVATE -fobjc-arc -Wall -Wextra)
target_compile_definitions(SuzuInput PRIVATE SUZU_SHELL_HASH="${SUZU_SHELL_HASH}")
target_link_libraries(SuzuInput PRIVATE "-framework InputMethodKit" "-framework AppKit")

# 前端：输入会话、候选窗、同步等全部逻辑。每次升级都可在进程内换新
add_library(SuzuFrontend MODULE ${SUZU_FRONTEND_SOURCES} ${SUZU_SHARED_SOURCES} "${SUZU_FRONTEND_GENERATED}/FrontendIdentity.swift")
set_target_properties(SuzuFrontend PROPERTIES
  PREFIX "" SUFFIX ".dylib"
  OUTPUT_NAME "SuzuFrontend"
  Swift_MODULE_NAME "SuzuFrontend_${SUZU_FRONTEND_ID}"
  Swift_LANGUAGE_VERSION 6
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/frontend")
# 通过 bridging header 导入 suzu_core.h（纯 C，不用 Swift 与 C++ 互操作）
# 分两项传，不用 SHELL:，否则路径里的空格会把参数拆开
target_compile_options(SuzuFrontend PRIVATE
  "-target" "${_swift_target}"
  "$<$<COMPILE_LANGUAGE:Swift>:-parse-as-library>"
  "$<$<COMPILE_LANGUAGE:Swift>:-import-objc-header>"
  "$<$<COMPILE_LANGUAGE:Swift>:${SUZU_FRONTEND_GENERATED}/Frontend-Bridging-Header.h>")
# 输入法进程不在链接时绑定核心，运行时从版本目录 dlopen（见 CoreBridge.swift、CoreSwap.swift）
target_include_directories(SuzuFrontend PRIVATE "${_core_include}" "${_render_include}" "${CMAKE_CURRENT_SOURCE_DIR}/Shared/Sources")
add_dependencies(SuzuInput suzu_input_core)
# 只导出入口函数：渲染核心的 C++ 弱符号不导出，两版才不会合并成一份
target_link_options(SuzuFrontend PRIVATE "SHELL:-Xlinker -exported_symbol -Xlinker _suzu_frontend_api")
target_link_libraries(SuzuFrontend PRIVATE suzu_render_core "-framework InputMethodKit" "-framework AppKit"
  "-framework Carbon" "-framework ApplicationServices" "-framework CoreText" "-framework CoreBluetooth" "-framework UserNotifications"
  "-framework AVFoundation" "-framework AudioToolbox")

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

# 绘境“添加元素”里的 3D 模型。场景主题不随包自带，从方寸画廊下载
file(GLOB _scene_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../core/render/themes/*.glb")
set_property(TARGET SuzuInput APPEND PROPERTY LINK_DEPENDS ${_scene_files})

# 把动态库放进应用包
set(_fw "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Frameworks")
add_custom_command(TARGET SuzuInput POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_icon_out}/Assets.car" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_shared_res}/AppIcon.icns" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/SuzuBrand.icns"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_input_res}/suzu_menu.pdf" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/SuzuMenuBarIcon.pdf"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${_input_res}/en.lproj" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/en.lproj"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${_input_res}/zh-Hans.lproj" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/zh-Hans.lproj"
  COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/scenes"
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/scenes"
  COMMAND ${CMAKE_COMMAND} -E copy ${_scene_files} "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/scenes/"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${_shared_res}/Fonts" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Resources/Fonts"
  COMMENT "复制图标、本地化资源与 3D 模型到应用包")

add_library(suzu_remote_bridge STATIC SuzuSettings/Sources/Sync/RemoteBridge.cpp)
target_compile_features(suzu_remote_bridge PRIVATE cxx_std_17)
target_include_directories(suzu_remote_bridge PUBLIC SuzuSettings/Sources/Sync)
target_link_libraries(suzu_remote_bridge PUBLIC suzu_sync_remote)

# 独立按需启动的 SwiftUI 设置 App（打包到 Suzu.app/Contents/Helpers/SuzuSettings.app）
add_executable(SuzuSettings MACOSX_BUNDLE ${SUZU_SETTINGS_SOURCES} ${SUZU_OFFLINE_SOURCES} ${SUZU_SHARED_SOURCES})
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
  "$<$<COMPILE_LANGUAGE:Swift>:${_settings_bridging_header}>"
  "$<$<AND:$<COMPILE_LANGUAGE:Swift>,$<CONFIG:Debug>>:-DDEBUG>")
target_include_directories(SuzuSettings PRIVATE "${_core_include}" "${_render_include}" "${CMAKE_CURRENT_SOURCE_DIR}/Shared/Sources")
target_link_libraries(SuzuSettings PRIVATE suzu_input_core suzu_render_core suzu_remote_bridge "-framework AppKit" "-framework SwiftUI" "-framework Carbon" "-framework Security")
set(_model_catalog "${SUZU_REPO_ROOT}/models.json")
set(_pleroma_catalog "${SUZU_REPO_ROOT}/pleroma.json")
set(_dict_catalog "${SUZU_REPO_ROOT}/dicts.json")
# 新用户的默认外观（方寸画廊的流溢），见 assets/default-theme/README.md
set(_default_theme_zip "${SUZU_REPO_ROOT}/assets/default-theme/emanation.zip")
set(_default_theme_json "${SUZU_REPO_ROOT}/assets/default-theme/emanation.json")
# 主题工具的说明（SuzuSettings theme guide）。字段和操作直接用核心的 README
set(_theme_features "${_settings_res}/theme-features.md")
set(_theme_format "${SUZU_REPO_ROOT}/core/render/themes/README.md")
set(_theme_edit "${SUZU_REPO_ROOT}/core/render/src/appearance/README.md")
set(_settings_strings "${_settings_res}/zh-Hans.lproj/Localizable.strings")
set_property(TARGET SuzuSettings APPEND PROPERTY LINK_DEPENDS
  "${_model_catalog}" "${_pleroma_catalog}" "${_dict_catalog}" "${_default_theme_zip}" "${_default_theme_json}"
  "${_theme_features}" "${_theme_format}" "${_theme_edit}"
  "${_settings_strings}" "${_icon_out}/Assets.car" "${_shared_res}/AppIcon.icns")
add_dependencies(SuzuSettings SuzuIconAssets)
# 仓库里编译好的那份，不在这里编译，见 PasswordKeeper/build.sh
set(_keeper "${CMAKE_CURRENT_SOURCE_DIR}/PasswordKeeper")
set(_keeper_out "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/XPCServices/izumiii.suzu.password-keeper.xpc/Contents")
set_property(TARGET SuzuSettings APPEND PROPERTY LINK_DEPENDS "${_keeper}/PasswordKeeper" "${_keeper}/Info.plist")
add_custom_command(TARGET SuzuSettings POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -f "$<TARGET_FILE:SuzuSettings>.d"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${_keeper_out}/MacOS"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_keeper}/Info.plist" "${_keeper_out}/"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_keeper}/PasswordKeeper" "${_keeper_out}/MacOS/"
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${_model_catalog}" "${_pleroma_catalog}" "${_dict_catalog}" "${_default_theme_zip}" "${_default_theme_json}"
    "${_icon_out}/Assets.car" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_shared_res}/AppIcon.icns" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/SuzuBrand.icns"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_theme_features}" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/theme-features.md"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_theme_format}" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/theme-format.md"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_theme_edit}" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/theme-edit.md"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${_settings_res}/Phanes" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/Phanes"
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/zh-Hans.lproj"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_settings_strings}"
    "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettings>/Resources/zh-Hans.lproj/")

# 输入源工具（注册、启用、回读、切换），不包成 .app，运行时 Dock 里不出现图标。
add_executable(suzu-input-source InputSourceTool/main.swift InputSourceTool/SandboxInputSourceCache.swift
  InputSourceTool/IndexPrebuilder.swift SuzuInput/Sources/Core/CoreRuntime.swift Shared/Sources/FeatureSpotlightRecord.swift)
set_target_properties(suzu-input-source PROPERTIES Swift_LANGUAGE_VERSION 6)
target_compile_options(suzu-input-source PRIVATE "-target" "${_swift_target}")
target_link_libraries(suzu-input-source PRIVATE "-framework Carbon")

# 设置启动器：安装时复制到 /Applications，供 Spotlight、启动台和 suzu:// 链接打开设置（见 SettingsLauncher/main.swift）
add_executable(SuzuSettingsLauncher MACOSX_BUNDLE SettingsLauncher/main.swift)
set_target_properties(SuzuSettingsLauncher PROPERTIES
  OUTPUT_NAME "SuzuSettingsLauncher"
  Swift_LANGUAGE_VERSION 6
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/SettingsLauncher/Info.plist.in"
  MACOSX_BUNDLE_GUI_IDENTIFIER "${SUZU_SETTINGS_BUNDLE_ID}.launcher"
  MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
target_compile_options(SuzuSettingsLauncher PRIVATE "-target" "${_swift_target}")
target_link_libraries(SuzuSettingsLauncher PRIVATE "-framework AppKit")
add_dependencies(SuzuSettingsLauncher SuzuIconAssets)
add_custom_command(TARGET SuzuSettingsLauncher POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -f "$<TARGET_FILE:SuzuSettingsLauncher>.d"
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettingsLauncher>/Resources"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_icon_out}/Assets.car" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettingsLauncher>/Resources/"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_shared_res}/AppIcon.icns" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuSettingsLauncher>/Resources/SuzuBrand.icns")

# 更新程序：设置下载完安装包后启动，装回用户目录并显示进度（见 Updater/main.swift）
add_executable(SuzuUpdater MACOSX_BUNDLE Updater/main.swift Shared/Sources/UpdateHandoff.swift)
set_target_properties(SuzuUpdater PROPERTIES
  OUTPUT_NAME "SuzuUpdater"
  Swift_LANGUAGE_VERSION 6
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Updater/Info.plist.in"
  MACOSX_BUNDLE_GUI_IDENTIFIER "${SUZU_SETTINGS_BUNDLE_ID}.updater"
  MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
target_compile_options(SuzuUpdater PRIVATE "-target" "${_swift_target}")
target_link_libraries(SuzuUpdater PRIVATE "-framework AppKit")
add_dependencies(SuzuUpdater SuzuIconAssets)
add_custom_command(TARGET SuzuUpdater POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -f "$<TARGET_FILE:SuzuUpdater>.d"
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:SuzuUpdater>/Resources"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_icon_out}/Assets.car" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuUpdater>/Resources/"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_shared_res}/AppIcon.icns" "$<TARGET_BUNDLE_CONTENT_DIR:SuzuUpdater>/Resources/SuzuBrand.icns")

set(_helpers "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Helpers")
add_custom_target(SuzuHelpers ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory "${_helpers}"
  COMMAND ${CMAKE_COMMAND} -E rm -rf "${_helpers}/SuzuSettings.app" "${_helpers}/SuzuSettingsLauncher.app" "${_helpers}/SuzuUpdater.app"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_BUNDLE_DIR:SuzuSettings>" "${_helpers}/SuzuSettings.app"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_BUNDLE_DIR:SuzuSettingsLauncher>" "${_helpers}/SuzuSettingsLauncher.app"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_BUNDLE_DIR:SuzuUpdater>" "${_helpers}/SuzuUpdater.app"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:suzu-input-source>" "${_helpers}/suzu-input-source"
  DEPENDS SuzuInput SuzuSettings SuzuSettingsLauncher SuzuUpdater suzu-input-source
  COMMENT "复制 SuzuSettings.app、设置启动器、更新程序和 suzu-input-source 到 Suzu.app/Contents/Helpers")

if(TARGET suzu_tinyasr)
  add_dependencies(suzu_voice_service suzu_tinyasr)
  add_custom_target(SuzuVoiceHelper ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:suzu_voice_service>" "${_helpers}/suzu-voice"
    DEPENDS SuzuHelpers suzu_voice_service
    COMMENT "复制语音进程到 Suzu.app/Contents/Helpers")
endif()

# 组装内置 Suzu 简体方案（固定版本的 rime-suzu + 白霜词库，方案组件换成原生占位组件）到 Contents/SharedSupport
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
    if(EXISTS "${_default_cfg}/.git")
      set(_cfg_dir "${_default_cfg}")
    endif()
  endif()
  set(_dict_dir "${SUZU_DICT_PACK_DIR}")

  if(_cfg_dir AND _dict_dir)
    add_custom_target(SuzuSharedData ALL
      COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/stage_shared_data.sh"
        "${SUZU_REPO_ROOT}" "${_cfg_dir}" "${_dict_dir}" "${_shared_out}" "${CMAKE_BINARY_DIR}/dict-packs"
      DEPENDS SuzuInput
      COMMENT "组装 Suzu 简体方案（固定版本的 rime-suzu + 白霜词库）到应用包 SharedSupport")
  elseif(SUZU_MAC_SHARED_DATA_DIR AND EXISTS "${SUZU_MAC_SHARED_DATA_DIR}/default.yaml")
    add_custom_target(SuzuSharedData ALL
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${SUZU_MAC_SHARED_DATA_DIR}" "${_shared_out}"
      DEPENDS SuzuInput
      COMMENT "复制 Rime 公共数据到应用包")
  else()
    message(WARNING "未找到 rime-suzu 仓库，未填充 SharedSupport（可设置 SUZU_RIME_CONFIG_DIR）")
  endif()
endif()

# 最后一步：写构建身份，放好核心与前端（见 stamp_build_identity.sh）
add_custom_target(SuzuBuildIdentity ALL
  COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/stamp_build_identity.sh"
    "$<TARGET_BUNDLE_DIR:SuzuInput>" "$<TARGET_FILE:suzu_input_core>" "$<TARGET_FILE:SuzuFrontend>"
    "${SUZU_FRONTEND_ID}" "${SUZU_SHELL_HASH}"
  DEPENDS SuzuInput SuzuFrontend SuzuHelpers suzu_input_core
  COMMENT "写入构建身份并放好输入核心")
if(TARGET SuzuSharedData)
  add_dependencies(SuzuBuildIdentity SuzuSharedData)
endif()

option(SUZU_MAC_FRONTEND_TESTS "构建无窗口的 macOS 前端测试" ON)
if(SUZU_MAC_FRONTEND_TESTS)
  enable_testing()
  add_executable(SuzuFrontendChecks
    Tests/FrontendChecks.swift
    Tests/CaretCommitChecks.swift
    Tests/CoreSwapChecks.swift
    Tests/PanelClickChecks.swift
    Tests/PlacementChecks.swift
    Tests/KeyChecks.swift
    SuzuInput/Sources/Core/CoreBridge.swift
    SuzuInput/Sources/Core/CoreRuntime.swift
    SuzuInput/Sources/Core/SuzuCoreApi.c
    SuzuInput/Sources/Input/RimeKey.swift
    SuzuInput/Sources/Input/KeyLag.swift
    SuzuInput/Sources/Input/FocusHint.swift
    SuzuInput/Sources/Input/EnglishIdleTimer.swift
    SuzuInput/Sources/Input/PanelAnchor.swift
    SuzuInput/Sources/Input/RefusedKey.swift
    SuzuInput/Sources/Input/InlineComposition.swift
  SuzuInput/Sources/Input/InlineDiag.swift
    SuzuInput/Sources/Input/HostTextEstimate.swift
    SuzuInput/Sources/Input/CaretTracker.swift
    SuzuInput/Sources/Voice/VoiceTrigger.swift
    SuzuInput/Sources/Voice/VoiceRecorder.swift
    SuzuInput/Sources/Voice/VoiceProcess.swift
    SuzuInput/Sources/Voice/VoiceBar.swift
    Tests/VoiceChecks.swift
    SuzuInput/Sources/UI/CandidatePanel.swift
    SuzuInput/Sources/UI/PanelClickArea.swift
    SuzuInput/Sources/UI/MenuBarIcon.swift
    SuzuInput/Sources/App/Subscriptions.swift
    Tests/MenuBarIconChecks.swift
    SuzuSettings/Sources/Migration/SquirrelMigrator.swift
    Tests/SkinChecks.swift
    Tests/MirrorChecks.swift
    Tests/SandboxCacheChecks.swift
    Tests/UpdateHandoffChecks.swift
    SuzuInput/Sources/App/RunningBundle.swift
    Shared/Sources/UpdateHandoff.swift
    InputSourceTool/SandboxInputSourceCache.swift
    InputSourceTool/IndexPrebuilder.swift
    Tests/IndexChecks.swift
    Tests/MotionChecks.swift
    ${SUZU_SHARED_SOURCES})
  set_target_properties(SuzuFrontendChecks PROPERTIES
    Swift_LANGUAGE_VERSION 6
    BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "@executable_path/Suzu.app/Contents/Frameworks")
  target_compile_options(SuzuFrontendChecks PRIVATE
    "-target" "${_swift_target}"
    "$<$<COMPILE_LANGUAGE:Swift>:-import-objc-header>"
    "$<$<COMPILE_LANGUAGE:Swift>:${_bridging_header}>")
  target_include_directories(SuzuFrontendChecks PRIVATE "${_core_include}" "${_render_include}" "${CMAKE_CURRENT_SOURCE_DIR}/Shared/Sources")
  target_link_libraries(SuzuFrontendChecks PRIVATE suzu_render_core "-framework AppKit" "-framework Carbon" "-framework CoreText")
  add_dependencies(SuzuFrontendChecks SuzuInput SuzuHelpers suzu_input_core SuzuBuildIdentity)
  add_test(NAME suzu_frontend_checks COMMAND SuzuFrontendChecks "${CMAKE_CURRENT_BINARY_DIR}/frontend-test")
  set_tests_properties(suzu_frontend_checks PROPERTIES TIMEOUT 20)

  # 离线同步：地址规则、HTTP，以及带真核心的两台设备对着本机的测试服务走一遍。只连 127.0.0.1，密码存在内存里
  add_executable(SuzuOfflineChecks
    Tests/OfflineChecks.swift
    Tests/OfflineAutoChecks.swift
    Tests/OfflineDevice.swift
    Tests/RemoteChecks.swift
    Tests/DavServer.swift
    SuzuInput/Sources/Core/CoreBridge.swift
    SuzuInput/Sources/Core/SuzuCoreApi.c
    SuzuInput/Sources/App/SyncHandle.swift
    SuzuInput/Sources/App/OfflineHost.swift
    SuzuSettings/Sources/Settings/AppToast.swift
    SuzuSettings/Sources/Settings/PageFont.swift
    Shared/Sources/UserDictControlIPC.swift
    Shared/Sources/OfflineAuto.swift
    ${SUZU_OFFLINE_SOURCES})
  set_target_properties(SuzuOfflineChecks PROPERTIES
    OUTPUT_NAME "Suzu 测试 - 离线同步"
    Swift_LANGUAGE_VERSION 6
    BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "@executable_path/Suzu.app/Contents/Frameworks")
  target_compile_options(SuzuOfflineChecks PRIVATE
    "-target" "${_swift_target}"
    "$<$<COMPILE_LANGUAGE:Swift>:-import-objc-header>"
    "$<$<COMPILE_LANGUAGE:Swift>:${_settings_bridging_header}>")
  target_include_directories(SuzuOfflineChecks PRIVATE "${_core_include}" "${_render_include}" "${CMAKE_CURRENT_SOURCE_DIR}/Shared/Sources")
  target_link_libraries(SuzuOfflineChecks PRIVATE suzu_input_core suzu_remote_bridge "-framework AppKit" "-framework Security")
  add_dependencies(SuzuOfflineChecks SuzuBuildIdentity)
  foreach(_part rules http devices auto)
    add_test(NAME suzu_offline_${_part} COMMAND SuzuOfflineChecks ${_part} "${CMAKE_CURRENT_BINARY_DIR}/offline-test")
    set_tests_properties(suzu_offline_${_part} PROPERTIES TIMEOUT 60)
  endforeach()

  # 外壳更换前端：用几种假前端检查顺序、拒绝和退回
  set(_fakes "${CMAKE_CURRENT_BINARY_DIR}/fake-frontends")
  function(suzu_fake_frontend id)
    add_library(FakeFrontend_${id} MODULE Tests/FakeFrontend.m)
    set_target_properties(FakeFrontend_${id} PROPERTIES PREFIX "" SUFFIX ".dylib" LIBRARY_OUTPUT_DIRECTORY "${_fakes}")
    target_include_directories(FakeFrontend_${id} PRIVATE Shell)
    target_compile_options(FakeFrontend_${id} PRIVATE -fobjc-arc)
    target_compile_definitions(FakeFrontend_${id} PRIVATE FAKE_ID=${id} FAKE_NAME="${id}" ${ARGN})
    target_link_libraries(FakeFrontend_${id} PRIVATE "-framework AppKit")
    add_dependencies(SuzuShellChecks FakeFrontend_${id})
  endfunction()
  add_executable(SuzuShellChecks Tests/ShellChecks.m Shell/FrontendHost.m)
  target_include_directories(SuzuShellChecks PRIVATE Shell)
  target_compile_options(SuzuShellChecks PRIVATE -fobjc-arc)
  target_compile_definitions(SuzuShellChecks PRIVATE SUZU_SHELL_HASH="test")
  target_link_libraries(SuzuShellChecks PRIVATE "-framework AppKit")
  suzu_fake_frontend(a)
  suzu_fake_frontend(b)
  suzu_fake_frontend(abi FAKE_ABI=99)
  suzu_fake_frontend(size FAKE_SIZE_DELTA=8)
  suzu_fake_frontend(fails FAKE_STARTS=false)
  suzu_fake_frontend(stuck FAKE_RELEASES=0)
  add_test(NAME suzu_password_keeper
    COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/Tests/password_keeper_test.sh" "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/keeper-test")
  set_tests_properties(suzu_password_keeper PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
  add_test(NAME suzu_shell_checks COMMAND SuzuShellChecks "${_fakes}")
  set_tests_properties(suzu_shell_checks PROPERTIES TIMEOUT 20)

  add_test(NAME suzu_settings_check
    COMMAND "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Helpers/SuzuSettings.app/Contents/MacOS/SuzuSettings"
            --check-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-test")
  add_test(NAME suzu_layout_check
    COMMAND "$<TARGET_BUNDLE_CONTENT_DIR:SuzuInput>/Helpers/SuzuSettings.app/Contents/MacOS/SuzuSettings"
            --check-layout "${CMAKE_CURRENT_BINARY_DIR}/layout-test")
  set_tests_properties(suzu_layout_check PROPERTIES TIMEOUT 40)

  # 外观包和场景的样例不打进 App，自检从源码目录读
  set_tests_properties(suzu_settings_check PROPERTIES TIMEOUT 40
    ENVIRONMENT "SUZU_THEME_FIXTURES=${_settings_res};SUZU_SCENE_FIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/../core/render/themes")
endif()
