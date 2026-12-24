#!/usr/bin/env bash
# 换入新版之前调用：给正在运行的输入法进程留住它启动时的应用包。
# 进程在进程内换新后不退出，可它的程序文件会随旧包删掉。系统按这个文件核对蓝牙、辅助功能等权限，找不到就一律当作没有授权。
# 副本全是硬链接，不占多少空间；进程退出后，下一个进程启动时删掉（RunningBundle.swift）。
# 建不成也照常安装。正式版 preinstall 与开发安装脚本共用。
#
# 用法：keep_running.sh <Suzu.app 的路径>
APP="$1"
ROOT="$HOME/Library/Application Support/Suzu/.running"
[[ -d "$APP" ]] || exit 0

for pid in $(/usr/bin/pgrep -U "$(/usr/bin/id -u)" -x Suzu); do
  KEEP="$ROOT/$pid"
  [[ -d "$KEEP" ]] && continue   # 之前换新时留过，进程用的还是那一份
  if ! { /bin/mkdir -p "$KEEP" && cd "$(/usr/bin/dirname "$APP")" && /bin/pax -rwl "$(/usr/bin/basename "$APP")" "$KEEP/"; }; then
    /bin/rm -rf "$KEEP"
    echo "$pid 没能留住旧应用包，权限要等进程重启后才恢复"
  fi
done
exit 0
