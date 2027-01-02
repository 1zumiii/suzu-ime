# 生成 tip_build_info.h，见 CMakeLists.txt 的 suzu_tip_build_info。
file(READ "${WINDOWS_DIR}/Installer/version.txt" product)
string(STRIP "${product}" product)
set(paths SuzuTIP SuzuProtocol SuzuTransport SuzuInputMenu)
execute_process(COMMAND git -C "${WINDOWS_DIR}" log -1 --format=%h --abbrev=12 -- ${paths}
                OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git -C "${WINDOWS_DIR}" status --porcelain -- ${paths}
                OUTPUT_VARIABLE dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT commit)
  set(commit "unknown")
elseif(dirty)
  string(APPEND commit "-dirty")
endif()
file(CONFIGURE OUTPUT "${OUT}" CONTENT "#pragma once
#define SUZU_TIP_PRODUCT \"${product}\"
#define SUZU_TIP_COMMIT \"${commit}\"
")
