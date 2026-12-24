#!/usr/bin/env bash
# 安装包本体的 preinstall：给正在运行的进程留住旧应用包，再由安装器写入新版。
# 另一个位置已经有 Suzu.app 时说明原因并停下，这时还没有写入任何文件。
# 选位置那一步拦不住：Distribution 的 volume-check 拿到的目标总是 /，分不出用户选了哪一项。
# 不替用户换位置：系统的输入法进程、沙盒应用的缓存和已打开的应用都记着旧位置，换了会打不了字，要注销才恢复。
DIR="$(cd "$(dirname "$0")" && pwd)"
source "$DIR/pkg_location.sh" || exit 0
if [[ ! -d "$OTHER" ]]; then
  /bin/rm -rf "$STAGE"   # 上次没装完留下的
  run /bin/bash -s -- "$APP" < "$DIR/keep_running.sh" || true
  exit 0
fi

if [[ "$OTHER" == "$SYSTEM_APP" ]]; then
  PLACE="为所有用户安装"
else
  PLACE="仅为我安装"
fi
echo "Suzu installer: 已经装在 $OTHER，不再装第二份"
if [[ -z "${COMMAND_LINE_INSTALL:-}" ]]; then
  run /usr/bin/osascript -e "display alert \"Suzu 已经装在另一个位置\" message \"这台电脑上的 Suzu 是“${PLACE}”的。请重新打开安装包，在“安装位置”中选择同一项。现有的 Suzu 没有改动。\" giving up after 120" >/dev/null 2>&1 || true
fi
exit 1
