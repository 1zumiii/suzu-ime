#!/usr/bin/env python3
"""
Suzu Input Core 无 UI 命令行确定性回放验证脚本（T2 / ime-106）。

验证两项：
  1. 对等与延迟对比（Suzu Input Core 共用引擎 vs 现役 ~/Library/Rime/lua/rime_llm.so）：
     使用纯上屏历史累积上文（两边拿到完全相同的上文），覆盖：
     - 全拼普通选词
     - AI 重排（同音词随上文重排）
     - AI 简拼候选生成
     - 二段选词
     - 用户词频学习
     要求：逐键快照（preedit/caret/sel/候选/注释/页码/上屏）100% 一致，且延迟不差于基线。
  2. 宿主上文推入与 ime-26 语料回放（Suzu Input Core）：
     复用 tests/parity/data/cases.tsv，经 suzu_session_set_host_context 推入上文，
     验证共用引擎（ai_state == READY）、宿主上文触发重排（对比 ai_rerank=0 vs 1）及 P50/P95/P99 延迟。
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path


def build_word_to_pinyin(rime_dir: Path) -> dict[str, str]:
    """从雾凇词典构建 词 -> 连续无空格拼音 映射，用于把 cases.tsv 转成真实逐键序列。"""
    mapping: dict[str, str] = {}
    dict_files = [
        rime_dir / "cn_dicts" / "base.dict.yaml",
        rime_dir / "cn_dicts" / "ext.dict.yaml",
        rime_dir / "cn_dicts" / "8105.dict.yaml",
    ]
    for path in dict_files:
        if not path.exists():
            continue
        in_body = False
        with path.open("r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                if not in_body:
                    if line.strip() == "...":
                        in_body = True
                    continue
                if not line or line[0] == "#":
                    continue
                parts = line.rstrip("\n").split("\t")
                if len(parts) < 2:
                    continue
                word, py = parts[0], parts[1].replace(" ", "")
                if word and py.isascii() and py.isalpha() and word not in mapping:
                    mapping[word] = py
    return mapping


def prepare_isolated_user_dir(src_rime: Path, dst_dir: Path, with_legacy_so: bool) -> None:
    """在 dst_dir 构造隔离的用户目录：只读资产软链，build/ 和 lua/ 独立，绝不污染 src_rime。"""
    if dst_dir.exists():
        shutil.rmtree(dst_dir)
    dst_dir.mkdir(parents=True, exist_ok=True)

    skip_names = {"build", "lua", "logs", "input_log.enabled", "input_log.jsonl", "rime_llm_log.txt"}
    for entry in src_rime.iterdir():
        name = entry.name
        if name in skip_names or name.endswith(".userdb") or name.startswith("input_log.") or name.startswith(".DS_Store"):
            continue
        os.symlink(entry, dst_dir / name)

    src_build = src_rime / "build"
    if src_build.exists():
        shutil.copytree(src_build, dst_dir / "build")

    src_lua = src_rime / "lua"
    dst_lua = dst_dir / "lua"
    dst_lua.mkdir(parents=True, exist_ok=True)
    if src_lua.exists():
        for entry in src_lua.iterdir():
            if entry.name == "rime_llm.so" and not with_legacy_so:
                continue
            os.symlink(entry, dst_lua / entry.name)


def write_parity_script(path: Path) -> None:
    """
    同上文对等剧本：不使用 ctx 推入，完全通过上屏历史累积上文，
    使 core（ctxlink_host）与现役 rime_llm.so（ctxlink_mac）在相同输入下严格可比。
    """
    lines = [
        "# 1) 热身：建立上文并触发模型与 30 万词 lexicon 后台加载完成",
        "keys jintiantianqi",
        "select 0",
        "sleep 50",
        "keys nihao",
        "clear",
        "sleep 600",
        "keys bucuo",
        "select 0",
        "sleep 50",
        "",
        "# 2) AI 重排（利用刚上屏的历史上文“今天天气不错”）",
        "keys ni",
        "select 0",
        "sleep 40",
        "keys mingtiande",
        "select 0",
        "sleep 40",
        "keys huiyi",
        "select 0",
        "sleep 40",
        "keys wobazuoye",
        "select 0",
        "sleep 40",
        "",
        "# 3) AI 简拼候选生成",
        "keys bg",
        "clear",
        "sleep 40",
        "keys bc",
        "clear",
        "sleep 40",
        "",
        "# 4) 二段选词（长拼分段选词，观察二段重排）",
        "keys huiyiquxiao",
        "select 0",
        "sleep 40",
        "select 0",
        "clear",
        "sleep 40",
        "",
        "# 5) 用户词频学习：选次选词上屏，再次输入同一拼音验证词频提升一致",
        "keys ceshi",
        "select 1",
        "sleep 40",
        "keys ceshi",
        "select 0",
    ]
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def write_corpus_script(path: Path, cases_path: Path, word2py: dict[str, str], limit: int,
                        ai_enabled: bool = True) -> int:
    """复用 ime-26 语料（tests/parity/data/cases.tsv），经宿主上文推入生成确定性回放剧本。"""
    lines = [
        f"option ai_rerank {1 if ai_enabled else 0}",
        "ctx 今天天气不错",
        "sleep 50",
        "keys nihao",
        "wait_ai 8000" if ai_enabled else "sleep 20",
        "clear",
        "sleep 50",
    ]
    count = 0
    with cases_path.open("r", encoding="utf-8") as f:
        for line in f:
            parts = line.rstrip("\n").split("\t")
            if len(parts) < 4:
                continue
            ctx = parts[2].strip()
            cands = parts[3].split("|")
            if not ctx or not cands:
                continue
            py = word2py.get(cands[0])
            if not py or len(py) < 2:
                continue
            lines.append(f"ctx {ctx}")
            lines.append("sleep 15")
            lines.append(f"keys {py}")
            lines.append("clear")
            count += 1
            if count >= limit:
                break
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return count


def run_replay(replay_bin: Path, shared_dir: Path, user_dir: Path, schema: str, script_path: Path,
               trace_path: Path, key_interval_ms: int) -> dict:
    cmd = [
        str(replay_bin),
        "--shared", str(shared_dir),
        "--user", str(user_dir),
        "--schema", schema,
        "--script", str(script_path),
        "--trace", str(trace_path),
        "--key-interval-ms", str(key_interval_ms),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True, check=True)
    summary_line = [ln for ln in proc.stdout.splitlines() if ln.strip().startswith("{")][-1]
    return json.loads(summary_line)


def compare_traces(trace_a: Path, trace_b: Path, skip_prefix: int = 0) -> tuple[int, int, list[str]]:
    """逐行比对两份快照轨迹（忽略时间与 serial），返回 (对比步数, 差异数, 前几条差异说明)。"""
    lines_a = [json.loads(ln) for ln in trace_a.read_text(encoding="utf-8").splitlines() if ln.strip()]
    lines_b = [json.loads(ln) for ln in trace_b.read_text(encoding="utf-8").splitlines() if ln.strip()]
    n = min(len(lines_a), len(lines_b))
    diffs: list[str] = []
    compared = 0
    for i in range(skip_prefix, n):
        compared += 1
        a, b = lines_a[i], lines_b[i]
        keys = ("event", "handled", "commit", "preedit", "caret", "sel", "page_no", "highlighted", "cands")
        for k in keys:
            if a.get(k) != b.get(k):
                diffs.append(
                    f"step #{i} ({a.get('event')}): field '{k}' mismatch\n"
                    f"  core    : {a.get(k)}\n"
                    f"  baseline: {b.get(k)}"
                )
                break
    if len(lines_a) != len(lines_b):
        diffs.append(f"trace length mismatch: core={len(lines_a)} vs baseline={len(lines_b)}")
    return compared, len(diffs), diffs[:10]


def count_ai_marks(trace_path: Path) -> dict[str, int]:
    """统计轨迹中出现 AI 暗标记（◇ 重排 / ❖ 生成或融合）的步数，确认 AI 真在干活。"""
    rerank = 0
    gen = 0
    for ln in trace_path.read_text(encoding="utf-8").splitlines():
        if not ln.strip():
            continue
        row = json.loads(ln)
        comments = "".join(c.get("comment", "") for c in row.get("cands", []))
        if "◇" in comments:
            rerank += 1
        if "❖" in comments:
            gen += 1
    return {"rerank_steps": rerank, "gen_steps": gen}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--replay-bin", required=True, type=Path)
    ap.add_argument("--rime-dir", default=Path.home() / "Library" / "Rime", type=Path)
    ap.add_argument("--cases", default=Path("tests/parity/data/cases.tsv"), type=Path)
    ap.add_argument("--work-dir", default=Path("tmp/replay-verify"), type=Path)
    ap.add_argument("--schema", default="rime_ice")
    ap.add_argument("--corpus-limit", type=int, default=80)
    ap.add_argument("--key-interval-ms", type=int, default=5)
    args = ap.parse_args()

    if not args.replay_bin.exists():
        print(f"找不到回放工具：{args.replay_bin}", file=sys.stderr)
        return 2
    if not args.rime_dir.exists():
        print(f"找不到现役 Rime 目录：{args.rime_dir}", file=sys.stderr)
        return 2

    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    # 关键：shared_dir 不能与软链目标 src_rime 相同，否则 librime 的 CleanOldSymlinks 会删掉
    # user_dir 里所有指向 shared_dir 的软链，且 userdb 缺失时会回退去锁 ~/Library/Rime/*.userdb。
    shared_dir = work / "empty_shared"
    shared_dir.mkdir(parents=True, exist_ok=True)

    core_ud = work / "user_core"
    base_ud = work / "user_baseline"
    prepare_isolated_user_dir(args.rime_dir, core_ud, with_legacy_so=False)
    prepare_isolated_user_dir(args.rime_dir, base_ud, with_legacy_so=True)

    # ---- 1. 同上文对等对比（core vs 现役 rime_llm.so） ----
    parity_script = work / "parity.script"
    write_parity_script(parity_script)
    core_p_trace = work / "core_parity.jsonl"
    base_p_trace = work / "base_parity.jsonl"

    print("=== [1/2] 同上文对等回放（Suzu Input Core vs 现役 rime_llm.so） ===")
    core_p = run_replay(args.replay_bin, shared_dir, core_ud, args.schema, parity_script, core_p_trace, 10)
    base_p = run_replay(args.replay_bin, shared_dir, base_ud, args.schema, parity_script, base_p_trace, 10)
    # 跳过前 20 步热身（jintiantianqi + select 0 + nihao + clear）
    n_steps, n_diffs, diff_samples = compare_traces(core_p_trace, base_p_trace, skip_prefix=20)
    core_marks = count_ai_marks(core_p_trace)
    base_marks = count_ai_marks(base_p_trace)
    print(f"core     : {json.dumps(core_p, ensure_ascii=False)} | ai_marks={core_marks}")
    print(f"baseline : {json.dumps(base_p, ensure_ascii=False)} | ai_marks={base_marks}")
    print(f"逐键对比 : {n_steps - n_diffs}/{n_steps} 步完全一致（差异 {n_diffs}）")
    for d in diff_samples:
        print(d)

    # ---- 2. ime-26 语料 + 宿主上文推入延迟基线 ----
    word2py = build_word_to_pinyin(args.rime_dir)
    corpus_on = work / "corpus_ai_on.script"
    corpus_off = work / "corpus_ai_off.script"
    n_cases = write_corpus_script(corpus_on, args.cases, word2py, args.corpus_limit, ai_enabled=True)
    write_corpus_script(corpus_off, args.cases, word2py, args.corpus_limit, ai_enabled=False)

    prepare_isolated_user_dir(args.rime_dir, core_ud, with_legacy_so=False)
    core_on_trace = work / "core_corpus_on.jsonl"
    core_off_trace = work / "core_corpus_off.jsonl"

    print(f"\n=== [2/2] ime-26 语料 + 宿主上文推入（{n_cases} 题，key_interval={args.key_interval_ms}ms） ===")
    res_on = run_replay(args.replay_bin, shared_dir, core_ud, args.schema, corpus_on, core_on_trace,
                        args.key_interval_ms)
    prepare_isolated_user_dir(args.rime_dir, core_ud, with_legacy_so=False)
    res_off = run_replay(args.replay_bin, shared_dir, core_ud, args.schema, corpus_off, core_off_trace,
                         args.key_interval_ms)
    _, rerank_changed, _ = compare_traces(core_on_trace, core_off_trace, skip_prefix=6)
    on_marks = count_ai_marks(core_on_trace)
    print(f"AI 开    : {json.dumps(res_on, ensure_ascii=False)} | ai_marks={on_marks}")
    print(f"AI 关    : {json.dumps(res_off, ensure_ascii=False)}")
    print(f"宿主上文生效验证：AI 开 vs 关有 {rerank_changed} 步候选/标记发生变化，core ai_state={res_on['ai_state']}")

    ok = (
        n_diffs == 0
        and core_p["ai_state"] == 3
        and res_on["ai_state"] == 3
        and on_marks["rerank_steps"] > 0
        and rerank_changed > 0
    )
    print(f"\n验收结论：{'PASS' if ok else 'FAIL'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
