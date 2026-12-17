#!/bin/bash
# 改动前后对照：同一份权重，分别用改动前、改动后两个核心构建给 1293 题留出集逐题打分，再逐题比较。
# 用于验收算子、推理后端与性能优化（改动不应改变打分）。固定基准对照在 tests/run_all.sh 里，两者互不替代。
# 用法：tests/parity/ab_compare.sh <改动前构建目录> <改动后构建目录> <模型.gguf> <词表.txt> [线程数，默认 2]
#   两个构建目录都是 core/ 的 CMake 构建目录（-DSUZU_BUILD_TOOLS=ON），里面要有 suzu_parity_cases。
#   通过条件：首选一致率不低于 SUZU_AB_MIN_TOP1（默认 99.9）。另报完整排序一致率与分数最大差，供验收记录。
#   SUZU_PARITY_DIR 可指向另一套题目（含 cases.tsv）。
set -u
[[ $# -ge 4 ]] || { sed -n 4,7p "$0"; exit 64; }
HERE="$(cd "$(dirname "$0")" && pwd)"
REF="${SUZU_PARITY_DIR:-$HERE/data}"
MIN="${SUZU_AB_MIN_TOP1:-99.9}"
THREADS="${5:-2}"
tool() {
  local t="$1/suzu_parity_cases"
  [[ -x "$t" ]] || t="$t.exe"
  [[ -x "$t" ]] || { echo "$1 里没有 suzu_parity_cases：用 -DSUZU_BUILD_TOOLS=ON 构建" >&2; exit 2; }
  echo "$t"
}
A="$(tool "$1")"; B="$(tool "$2")"
for f in "$3" "$4" "$REF/cases.tsv"; do [[ -f "$f" ]] || { echo "找不到 $f" >&2; exit 2; }; done
T="$(mktemp -d "${TMPDIR:-/tmp}/suzu_ab.XXXX")"
trap 'rm -rf "$T"' EXIT
"$A" "$3" "$4" "$REF/cases.tsv" "$T/base.tsv" "$THREADS" >/dev/null 2>&1 || { echo "改动前构建打分失败" >&2; exit 1; }
"$B" "$3" "$4" "$REF/cases.tsv" "$T/new.tsv" "$THREADS" >/dev/null 2>&1 || { echo "改动后构建打分失败" >&2; exit 1; }
out="$(python3 -I "$HERE/compare.py" "$T/base.tsv" "$T/new.tsv")"
echo "$out"
pct="$(grep "top-1 agreement" <<<"$out" | sed -E 's/.*= ([0-9.]+)%.*/\1/')"
if python3 -c "import sys; sys.exit(0 if float('${pct:-0}') >= float('$MIN') else 1)"; then echo "OK（首选一致率 ${pct}% ≥ ${MIN}%）"
else echo "FAIL（首选一致率 ${pct}% < ${MIN}%）"; exit 1; fi
