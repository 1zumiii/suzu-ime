#!/bin/bash
# 在 Linux / macOS 主机上跑推理核心的全部测试（不需要真机）。
# 用法：tests/run_all.sh <构建目录> <suzu.gguf> <suzu.vocab.txt> [--quick] [--serial | --parallel]
#   路径可以是相对路径（相对于当前目录），脚本会先转成绝对路径并检查文件存在。
#   <构建目录>：core/ 的 CMake 构建目录，用 -DSUZU_BUILD_TOOLS=ON 构建，需要 suzu_engine_test 与 suzu_parity_cases；
#     有 rimellmd 时一并测守护进程（只在 Linux 上构建）
#   --quick：跳过守护进程的破坏性测试
#   --serial / --parallel：三组测试依次或并行运行。引擎测试、留出集对照、守护进程测试互不依赖，各用各的进程、端口与临时目录；
#   默认在 6 核及以上的机器上并行，核数更少时依次运行（CPU 不够时，计时检查会因为超时而失败）。
#   每个测试后面的括号是它的耗时。引擎测试组里有计时检查，组内始终依次运行。
#   业务层、方案工具与管线的单测不需要模型，见 tests/README.md。
set -u
REPO="$(cd "$(dirname "$0")/.." && pwd)"
[[ $# -ge 3 ]] || { sed -n 3,9p "$0"; exit 64; }
abspath() { [[ -e "$1" ]] || { echo "找不到 $1" >&2; exit 2; }; (cd "$(dirname "$1")" && echo "$(pwd -W 2>/dev/null || pwd)/$(basename "$1")"); }   # Git Bash: C:/...
B="$(abspath "$1")"; MODEL="$(abspath "$2")"; VOCAB="$(abspath "$3")"; shift 3
EXE=""; [[ -f "$B/suzu_engine_test.exe" ]] && EXE=".exe"
ET="$B/suzu_engine_test$EXE"
[[ -x "$ET" ]] || { echo "$B 里没有 suzu_engine_test：用 -DSUZU_BUILD_TOOLS=ON 构建（见 core/README.md）"; exit 2; }
QUICK=0
CORES="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)"
SERIAL=$(( CORES < 6 ? 1 : 0 ))
for a in "$@"; do
  case "$a" in --quick) QUICK=1 ;; --serial) SERIAL=1 ;; --parallel) SERIAL=0 ;; *) echo "未知选项 $a"; exit 64 ;; esac
done
T="$(mktemp -d "${TMPDIR:-/tmp}/suzu_tests.XXXX")"
START=$SECONDS
# 先确认模型能加载：加载失败时后面每个测试都会失败，没有必要逐个跑
if ! "$ET" student "$MODEL" "$VOCAB" "$T/probe" >/dev/null 2>&1; then
  echo "模型加载失败或学生模型测试不通过，测试中止。日志：$(tail -3 "$T/probe/rime_llm_log.txt" 2>/dev/null)"
  rm -rf "$T"; exit 1
fi
# run <名称> <命令…>：只输出结论、耗时与失败的检查；失败时在 $T/failed 里记一行
run() {
  local name="$1"; shift
  local t0=$SECONDS
  local out; out="$("$@" 2>/dev/null)"; local rc=$?
  local dt=$((SECONDS - t0))
  if [[ $rc -eq 0 ]] && ! grep -q "^FAIL" <<<"$out"; then echo "ok    $name (${dt}s)"
  else
    echo "FAIL  $name (exit $rc, ${dt}s)"; grep -E "^FAIL" <<<"$out" | sed 's/^/      /'
    echo "$name" >> "$T/failed"
  fi
}
d() { mkdir -p "$T/$1"; echo "$T/$1"; }   # 每个测试用自己的临时目录（有的测试会清空它）

# 第一组：推理核心的端到端测试（含计时检查，依次运行）
engine_tests() {
  run "engine student"        "$ET" student "$MODEL" "$VOCAB" "$T/student"
  if [[ -x "$B/suzu_ctx_test$EXE" ]]; then run "ctx_slots_test" "$B/suzu_ctx_test$EXE" "$MODEL" "$VOCAB"; fi
  if [[ -x "$B/suzu_sg_test$EXE" ]]; then run "score_gen_test" "$B/suzu_sg_test$EXE" "$MODEL" "$VOCAB" 200; fi
  local c
  for c in gen ctx_miss idle race loading reinit toggles exit_wait exit_window; do
    run "engine $c" "$ET" "$c" "$MODEL" "$VOCAB" "$T/e_$c"
  done
}
# 第二组：留出集与固定基准逐题核对（首选一致率不低于 99.9%），按权重的 sha256 前 16 位挑基准。
# 新增模型或有意改动打分时重新生成基准（见 tests/README.md），并在这里登记
parity_base() {
  case "$1" in
    28782d8df7edc0b8) echo res_pg200.tsv ;;    # Suzu-UER6-PG200
    62017d0b8b9693a5) echo res_pg100.tsv ;;    # Suzu-UER12-PG100
    bc0ab1ea75b538f6) echo res_sophia.tsv ;;   # Suzu-Pleroma-Sophia
  esac
}
parity() {
  # 题目与基准在 tests/parity/data/；换一套时用环境变量 SUZU_PARITY_DIR 指向含 cases.tsv 与基准文件的目录
  local REF="${SUZU_PARITY_DIR:-$REPO/tests/parity/data}"
  local sha; sha="$( (shasum -a 256 "$MODEL" 2>/dev/null || sha256sum "$MODEL" 2>/dev/null) | cut -c1-16)"
  local PARITY_BASE; PARITY_BASE="$(parity_base "$sha")"
  # 基准分数只对生成它的那份权重有意义，没有登记的权重跳过此项
  [[ -n "$PARITY_BASE" ]] || { echo "skip  holdout parity（没有 sha256 前缀 ${sha} 的基准）"; return; }
  [[ -f "$REF/cases.tsv" && -f "$REF/$PARITY_BASE" ]] || { echo "skip  holdout parity（${REF} 里没有 cases.tsv 或 ${PARITY_BASE}）"; return; }
  local t0=$SECONDS
  "$B/suzu_parity_cases$EXE" "$MODEL" "$VOCAB" "$REF/cases.tsv" "$T/parity.tsv" 2 >/dev/null 2>&1
  local line pct
  line="$(python3 -I parity/compare.py "$REF/$PARITY_BASE" "$T/parity.tsv" | grep "top-1 agreement")"
  pct="$(sed -E 's/.*= ([0-9.]+)%.*/\1/' <<<"$line")"
  if python3 -c "import sys; sys.exit(0 if float('${pct:-0}') >= 99.9 else 1)"; then echo "ok    holdout parity ($line, $((SECONDS - t0))s)"
  else echo "FAIL  holdout parity ($line)"; echo parity >> "$T/failed"; fi
}

# 第三组：守护进程（主机构建）
daemon_tests() {
  [[ -x "$B/rimellmd" ]] || { echo "skip  test_daemon.py（构建目录里没有 rimellmd）"; return; }
  local chaos="--chaos"; [[ $QUICK -eq 1 ]] && chaos=""
  run "test_daemon.py --host $chaos" python3 -I daemon/test_daemon.py --host "$B/rimellmd" "$MODEL" "$VOCAB" $chaos
  # 嵌入方式（Android 应用自己的推理服务走的路径）
  if [[ -x "$B/rimellm_embedded" ]]; then run "test_embedded.py" python3 -I daemon/test_embedded.py "$B/rimellm_embedded" "$MODEL" "$VOCAB"
  else echo "skip  test_embedded.py（构建目录里没有 rimellm_embedded）"; fi
}

cd "$REPO/tests"
if [[ $SERIAL -eq 1 ]]; then
  engine_tests; parity; daemon_tests
else
  parity > "$T/out_parity" &
  p1=$!
  daemon_tests > "$T/out_daemon" &
  p2=$!
  engine_tests
  wait $p1 $p2
  cat "$T/out_parity" "$T/out_daemon"
fi

fails=0; [[ -f "$T/failed" ]] && fails=$(wc -l < "$T/failed" | tr -d ' ')
rm -rf "$T"
echo; [[ $fails -eq 0 ]] && echo "ALL OK ($((SECONDS - START))s)" || echo "$fails FAILED ($((SECONDS - START))s)"
exit $((fails > 0))
