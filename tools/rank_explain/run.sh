#!/bin/sh
# 候选排序解释工具 · 一键复现（在仓库根目录下运行：sh tools/rank_explain/run.sh）
# 依赖：CMake 3.20+、C++17 编译器、Python 3、sh。不联网，只在 tmp/ 下写构建目录、模拟用户目录和输出。
# 退出状态：0 全部通过；非 0 为失败步骤数。每一步的退出状态写在 tmp/rank-explain-out/status.txt。
set -u
J=${JOBS:-2}
case "$J" in ''|*[!0-9]*|0) echo "JOBS 必须为正整数" >&2; exit 2;; esac
OUT=tmp/rank-explain-out
mkdir -p "$OUT"
: > "$OUT/status.txt"
export PYTHONDONTWRITEBYTECODE=1
fail=0
step() {   # step 名字 命令…
    name=$1; shift
    "$@" > "$OUT/$name.log" 2>&1
    rc=$?
    echo "$name $rc" >> "$OUT/status.txt"
    echo "[$rc] $name"
    [ $rc -eq 0 ] || fail=$((fail + 1))
}
# 1. 回归：观察点编译关（生产构建同款）
step ctest-off sh -c "cmake -S core/logic/tests -B tmp/rank-explain-tests -DCMAKE_BUILD_TYPE=Release && cmake --build tmp/rank-explain-tests -j $J && ctest --test-dir tmp/rank-explain-tests --output-on-failure"
# 2. 回归：观察点编译开（接收器为空，等于开关开着但没人看）
step ctest-on sh -c "cmake -S core/logic/tests -B tmp/rank-explain-tests-explain -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS=-DSUZU_RANK_EXPLAIN=1 && cmake --build tmp/rank-explain-tests-explain -j $J && ctest --test-dir tmp/rank-explain-tests-explain --output-on-failure"
# 3. 工具两种构建
step build-tool-on sh -c "cmake -S tools/rank_explain -B tmp/rank-explain-on -DCMAKE_BUILD_TYPE=Release -DSUZU_RANK_EXPLAIN=ON && cmake --build tmp/rank-explain-on -j $J"
step build-tool-off sh -c "cmake -S tools/rank_explain -B tmp/rank-explain-off -DCMAKE_BUILD_TYPE=Release -DSUZU_RANK_EXPLAIN=OFF && cmake --build tmp/rank-explain-off -j $J"
# 4. 合成用例 → 解释 JSON + Markdown + 自动断言（演示模式显示合成用例文字）
step explain-demo python3 -I tools/rank_explain/rank_explain.py run --bin tmp/rank-explain-on/suzu_rank_explain \
    --cases tools/rank_explain/fixtures/cases.json --out "$OUT/demo" --demo
# 5. 同一批用例的匿名模式（没有任何文字，只有编号与数值）
step explain-anon python3 -I tools/rank_explain/rank_explain.py run --bin tmp/rank-explain-on/suzu_rank_explain \
    --cases tools/rank_explain/fixtures/cases.json --out "$OUT/anon"
# 6. 开关前后对照：观察点编译关 / 编译开接收器空 / 接收器开
step compare python3 -I tools/rank_explain/rank_explain.py compare --on tmp/rank-explain-on/suzu_rank_explain \
    --off tmp/rank-explain-off/suzu_rank_explain --cases tools/rank_explain/fixtures/cases.json --out "$OUT"
# 7. 合成回放记录：C++ 重算与 tools/replay.py 都与记录首位比较
step replay-check python3 -I tools/rank_explain/replay_check.py --bin tmp/rank-explain-on/suzu_rank_explain \
    --cases tools/rank_explain/fixtures/cases.json --out "$OUT"
# 8. 匿名输出里不能出现合成用例的文字
step replay-cli python3 -B tools/replay.py --check "$OUT/synthetic_select_replay.jsonl"
step privacy-check python3 -I tools/rank_explain/privacy_check.py --cases tools/rank_explain/fixtures/cases.json \
    "$OUT/anon/explain.json" "$OUT/anon/explain.md" "$OUT/replay-synth/replay_explain.json"
echo "失败步骤 $fail 个；明细 $OUT/status.txt"
exit $fail
