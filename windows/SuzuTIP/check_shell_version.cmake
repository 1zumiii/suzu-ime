# 外壳源码改了，shell_version.h 里的编号就要加 1，否则安装程序不会替换用户机器上的外壳。
# shell_sources.txt 每行一个“编号 哈希”，哈希按源码算（忽略换行符差异），与编译器无关。
#   cmake -DDIR=<SuzuTIP> -P check_shell_version.cmake            核对
#   cmake -DDIR=<SuzuTIP> -DUPDATE=ON -P check_shell_version.cmake  记下当前编号（发布过的编号不要改）
set(all "")
foreach(f core_api.h core_store.cpp core_store.h dll_main.cpp guids.h icon_resources.h shell.rc shell_service.cpp shell_service.h
          suzu_tip.def)
  file(READ "${DIR}/src/${f}" text)
  string(REPLACE "\r\n" "\n" text "${text}")
  string(SHA256 one "${text}")
  string(APPEND all "${f} ${one}\n")
endforeach()
file(SHA256 "${DIR}/../../assets/branding/windows/app.ico" brand_hash)
string(APPEND all "assets/branding/windows/app.ico ${brand_hash}\n")
string(SHA256 now "${all}")
file(READ "${DIR}/src/shell_version.h" text)
string(REGEX MATCH "SUZU_TIP_SHELL_VERSION ([0-9]+)" _ "${text}")
set(version "${CMAKE_MATCH_1}")
file(READ "${DIR}/shell_sources.txt" table)
string(REGEX MATCH "(^|\n)${version} ([0-9a-f]+)" _ "${table}")
if(CMAKE_MATCH_2 STREQUAL now)
  message(STATUS "shell ${version} ok")
elseif(UPDATE)
  string(REGEX REPLACE "(^|\n)${version} [0-9a-f]+\n" "\\1" table "${table}")
  file(WRITE "${DIR}/shell_sources.txt" "${table}${version} ${now}\n")
else()
  message(FATAL_ERROR "外壳源码与编号 ${version} 记录的不一致。这个编号发布过：把 shell_version.h 里的编号加 1，再用 -DUPDATE=ON 记下；还没发布过：直接用 -DUPDATE=ON。")
endif()
