# 算外壳与前端的标识，并生成前端专用的桥接头文件和 Swift 源码。由 CMakeLists.txt 在配置时引入。
#
# 前端标识是全部编译输入的摘要：源码、头文件、渲染核心、编译选项、架构、编译器和 SDK。同样的输入总得到同样的标识，
# 有任何不同就换一个。它用在四处：
#   - 文件名 SuzuFrontend_<标识>.dylib。同一路径的库 dyld 只加载一次，换名才能加载新版；
#   - 模块名 SuzuFrontend_<标识>。新旧两版在同一进程里，类名靠它区分；
#   - C 结构体的后缀。Swift 按名字共用导入的 C 类型信息，两版布局不同时不改名会用错大小；
#   - Info.plist 的 SuzuFrontendHash，判断要不要换。
# 任一输入改动都会重新配置。

# files 按仓库相对路径计入，与检出位置无关
function(suzu_digest out extra)
  set(_text "${extra}")
  set(_files ${ARGN})
  list(REMOVE_DUPLICATES _files)
  list(SORT _files)
  foreach(_file IN LISTS _files)
    file(SHA256 "${_file}" _sum)
    file(RELATIVE_PATH _name "${SUZU_REPO_ROOT}" "${_file}")
    string(APPEND _text "\n${_name} ${_sum}")
  endforeach()
  # CMake 自己的文件本来就会触发重新配置，重复登记会报错
  list(FILTER _files EXCLUDE REGEX "(CMakeLists\\.txt|\\.cmake)$")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_files})
  string(SHA256 _sum "${_text}")
  string(SUBSTRING "${_sum}" 0 12 _sum)
  set(${out} "${_sum}" PARENT_SCOPE)
endfunction()

execute_process(COMMAND xcrun -f swiftc OUTPUT_VARIABLE _swiftc OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${_swiftc}" --version OUTPUT_VARIABLE _swift_version ERROR_VARIABLE _swift_driver COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND xcrun --show-sdk-path OUTPUT_VARIABLE _sdk OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
file(REAL_PATH "${_sdk}" _sdk)
file(SHA256 "${_sdk}/SDKSettings.json" _sdk_sum)
# 升级 Xcode 或命令行工具后重新配置
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_swiftc}" "${_sdk}/SDKSettings.json")
string(TOUPPER "${CMAKE_BUILD_TYPE}" _type)
set(_toolchain "${_swift_version}${_swift_driver}|${_sdk_sum}|${_swift_target}|${CMAKE_BUILD_TYPE}")
foreach(_lang C CXX OBJC Swift)
  string(APPEND _toolchain "|${CMAKE_${_lang}_FLAGS} ${CMAKE_${_lang}_FLAGS_${_type}} ${CMAKE_${_lang}_COMPILER_VERSION}")
endforeach()

file(GLOB _shell_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shell/*.[hm]")
# 外壳变了要重启进程，所以不计编译器版本。权限的用途说明等 Info.plist 内容也要重启才生效
suzu_digest(SUZU_SHELL_HASH "${_swift_target}|${CMAKE_BUILD_TYPE}" ${_shell_files} "${CMAKE_CURRENT_SOURCE_DIR}/SuzuInput/Info.plist.in")

file(GLOB_RECURSE _native_files CONFIGURE_DEPENDS
  "${_core_include}/*.h" "${_render_include}/*.h" "${_render_include}/../src/*" "${CMAKE_CURRENT_SOURCE_DIR}/Shared/Sources/*.h")
list(TRANSFORM _native_files REPLACE "/include/\\.\\./" "/")
set(_frontend_files ${SUZU_FRONTEND_SOURCES} ${SUZU_SHARED_SOURCES})
list(TRANSFORM _frontend_files PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
suzu_digest(SUZU_FRONTEND_ID "${_toolchain}" ${_frontend_files} ${_native_files}
  "${CMAKE_CURRENT_SOURCE_DIR}/Shell/SuzuFrontendAPI.h" "${SUZU_REPO_ROOT}/core/render/CMakeLists.txt"
  "${CMAKE_CURRENT_LIST_FILE}")

# 桥接头文件里所有 C 结构体和枚举都带上标识，Swift 源码仍用原名
set(SUZU_FRONTEND_GENERATED "${CMAKE_CURRENT_BINARY_DIR}/frontend-generated")
set(_types "")
foreach(_header "${_core_include}/suzu_core.h" "${CMAKE_CURRENT_SOURCE_DIR}/Shared/Sources/SuzuCoreApi.h"
        "${_render_include}/suzu/render/c_api.h" "${_render_include}/suzu/appearance/c_api.h")
  file(READ "${_header}" _content)
  string(REGEX MATCHALL "\n} *Suzu[A-Za-z0-9]+;" _found "${_content}")
  list(APPEND _types ${_found})
endforeach()
list(TRANSFORM _types REPLACE "[^A-Za-z0-9]" "")
list(REMOVE_DUPLICATES _types)
set(_defines "")
set(_aliases "")
foreach(_name IN LISTS _types)
  string(APPEND _defines "#define ${_name} ${_name}_${SUZU_FRONTEND_ID}\n")
  string(APPEND _aliases "typealias ${_name} = ${_name}_${SUZU_FRONTEND_ID}\n")
endforeach()
file(CONFIGURE OUTPUT "${SUZU_FRONTEND_GENERATED}/Frontend-Bridging-Header.h" @ONLY CONTENT
"// 由 cmake_frontend_identity.cmake 生成
@_defines@#include \"@_bridging_header@\"
#import \"@CMAKE_CURRENT_SOURCE_DIR@/Shell/SuzuFrontendAPI.h\"
")
file(CONFIGURE OUTPUT "${SUZU_FRONTEND_GENERATED}/FrontendIdentity.swift" @ONLY CONTENT
"// 由 cmake_frontend_identity.cmake 生成
let frontendIdentity = \"@SUZU_FRONTEND_ID@\"
@_aliases@")
message(STATUS "Suzu 外壳 ${SUZU_SHELL_HASH}，前端 ${SUZU_FRONTEND_ID}")
