#!/usr/bin/env bash
# 新的 Suzu.app 换入之后调用：正在运行的输入法进程支持进程内换新（suzu_runtime.txt 里 swap=1）时，
# 先请它换上新的前端和核心，它答应（accepted）或已是新版（current）就不结束进程，宿主的输入连接不断；
# 回答 restart（外壳有改动等，回答前已等组字结束），或进程不支持换新（swap=0），就有序结束进程，由系统按需拉起新版；
# 回答 unknown、没有回答或状态文件对不上时，读不到构建身份，不动进程，只报告。
# 正式版 postinstall 与开发安装脚本共用。每个进程输出一行：<pid> kept|stopped|untouched <回答>
SUPPORT="$HOME/Library/Application Support/Suzu"
STATE="$SUPPORT/suzu_runtime.txt"
REPLY="$SUPPORT/suzu_swap_reply.txt"

for pid in $(/usr/bin/pgrep -U "$(/usr/bin/id -u)" -x Suzu); do
  action=untouched
  answer=none
  if /usr/bin/grep -qx "pid=$pid" "$STATE" 2>/dev/null && /usr/bin/grep -qx "swap=0" "$STATE" 2>/dev/null; then
    action=stop
    answer=no-swap
  elif /usr/bin/grep -qx "pid=$pid" "$STATE" 2>/dev/null && /usr/bin/grep -qx "swap=1" "$STATE" 2>/dev/null; then
    /bin/rm -f "$REPLY"
    if /bin/kill -USR1 "$pid" 2>/dev/null; then
      for _ in $(/usr/bin/seq 1 100); do
        if [[ -f "$REPLY" ]]; then
          read -r reply_pid reply_answer < "$REPLY" || true
          if [[ "$reply_pid" == "$pid" ]]; then
            answer="$reply_answer"
            case "$answer" in
              accepted|current) action=keep ;;
              restart) action=stop ;;
            esac
            break
          fi
        fi
        /bin/sleep 0.1
      done
    fi
  fi
  case "$action" in
    keep) echo "$pid kept $answer" ;;
    stop) /bin/kill -TERM "$pid" 2>/dev/null || true; echo "$pid stopped $answer" ;;
    *) echo "$pid untouched $answer：读不到构建身份，未替换。新版在进程重启后生效" ;;
  esac
done

# 关掉旧版设置窗口。同一个程序带 theme 参数运行时是给 AI 应用用的主题服务，它会自己换成新版，不能结束，否则连接会断
for pid in $(/usr/bin/pgrep -U "$(/usr/bin/id -u)" -x SuzuSettings); do
  case "$(/bin/ps -o command= -p "$pid")" in
    *"/SuzuSettings theme "*) echo "$pid kept theme-service" ;;
    *) /bin/kill -TERM "$pid" 2>/dev/null || true ;;
  esac
done
exit 0
