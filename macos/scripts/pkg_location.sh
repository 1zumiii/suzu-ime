# 由安装包的脚本引入。“为所有用户安装”时安装器以 root 运行，装在 /Library/Input Methods；
# “仅为我安装”时以当前用户运行，装在 ~/Library/Input Methods。
# 设好 APP（本次装的位置）、OTHER（另一个位置）和 run（以当前登录用户的身份执行）。没有人登录时返回 1。
SYSTEM_APP="/Library/Input Methods/Suzu.app"
if [[ "$(/usr/bin/id -u)" == 0 ]]; then
  LOGIN_USER="$(/usr/bin/stat -f %Su /dev/console)"
  case "$LOGIN_USER" in ""|root|loginwindow|_mbsetupuser) return 1 ;; esac
  LOGIN_UID="$(/usr/bin/id -u "$LOGIN_USER")" || return 1
  LOGIN_HOME="$(/usr/bin/dscl . -read "/Users/$LOGIN_USER" NFSHomeDirectory | /usr/bin/sed -n 's/^NFSHomeDirectory: //p')"
  [[ -d "$LOGIN_HOME" ]] || return 1
  APP="$SYSTEM_APP"
  OTHER="$LOGIN_HOME/Library/Input Methods/Suzu.app"
  run() {
    /bin/launchctl asuser "$LOGIN_UID" /usr/bin/sudo -u "$LOGIN_USER" -H \
      /usr/bin/env ${COMMAND_LINE_INSTALL:+"COMMAND_LINE_INSTALL=$COMMAND_LINE_INSTALL"} "$@"
  }
else
  APP="$HOME/Library/Input Methods/Suzu.app"
  OTHER="$SYSTEM_APP"
  run() { "$@"; }
fi
TOOL="$APP/Contents/Helpers/suzu-input-source"
