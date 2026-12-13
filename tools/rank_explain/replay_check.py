#!/usr/bin/env python3
"""回放一致性核对（合成）：用合成用例在真实业务层里生成 select_replay 形状的记录（rp 与选词记录同构），
再分别用 rank_explain.py replay（C++ unified_* 函数）和 tools/replay.py 的 unified_top 重算首位，与记录的首位比较。

只用合成用例，不读真实用户目录。输出 tmp 下的合成回放文件与核对结果 JSON。

用法（在 suzu-ime/ 下）：
  python3 -I tools/rank_explain/replay_check.py --bin tmp/rank-explain-on/suzu_rank_explain \
      --cases tools/rank_explain/fixtures/cases.json --out tmp/rank-explain-out
退出状态：0 两边与记录全部一致（第二阶段等无法离线重算的记录单列）；1 有不一致；2 用法或驱动错误。
"""
import argparse
import json
import os
import subprocess
import sys

sys.dont_write_bytecode = True   # 不在源码树里留 __pycache__
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, ".."))
import rank_explain as rx  # noqa: E402
import replay as rpy        # noqa: E402  tools/replay.py


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--cases", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--scratch", default="tmp/rank-explain-scratch")
    a = ap.parse_args()
    data = json.load(open(a.cases, encoding="utf-8"))
    os.makedirs(a.out, exist_ok=True)
    recs = []
    for case in data["cases"]:
        out = rx.run_driver(a.bin, rx.to_script(dict(case, stats=True), data["readings"], explain=False), a.scratch)[0]
        si = out.get("select_info") or {}
        if not si.get("rp"):
            continue          # 跳过重排、没有打分组的用例不写 rp（与 rerank_filter 相同）
        rp = si["rp"] if isinstance(si["rp"], dict) else json.loads(si["rp"])
        recs.append({"v": 1, "id": case["id"], "kind": "anchor", "ar": 1.0, "input": case["input"],
                     "chosen": si.get("ft"), "ft": si.get("ft"), "of": si.get("of"), "s1": si.get("s1"),
                     "gated": si.get("gated"), "post_head": si["post_head"], "rp": rp, "_final0": out["final"][0]["text"]})
    path = os.path.join(a.out, "synthetic_select_replay.jsonl")
    with open(path, "w", encoding="utf-8") as f:
        for r in recs:
            f.write(json.dumps({k: v for k, v in r.items() if not k.startswith("_")}, ensure_ascii=False) + "\n")
    # 1) C++ 函数重算
    p = subprocess.run([sys.executable, "-I", os.path.join(HERE, "rank_explain.py"), "replay", "--bin", a.bin, path,
                        "--out", os.path.join(a.out, "replay-synth"), "--details", "--scratch", a.scratch],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if p.returncode != 0:
        print(p.stderr.decode(), file=sys.stderr)
        return 2
    cxx = json.load(open(os.path.join(a.out, "replay-synth", "replay_explain.json"), encoding="utf-8"))["records"]
    # 2) tools/replay.py 当时配置
    if not recs or len(cxx) != len(recs):
        raise RuntimeError("回放记录数量不符")
    rows, bad = [], 0
    for r, c in zip(recs, cxx):
        outside = rpy.outside_ranked_head(r)
        top_py, known = (None, False) if outside else rpy.evaluate(r, {}, None)
        py_ok = (top_py == r["ft"]) if known else None
        cx = c["final_top_check"]
        cx_ok = cx.startswith("不可比较") if outside else (cx == "一致" or
                 (bool(r["rp"].get("s2")) and cx.startswith("unknown")))
        same = r["ft"] == r["_final0"]
        bad += not same or outside != bool(r["rp"].get("pinned")) or (not outside and not known)
        rows.append({"id": r["id"], "outside": outside, "recorded_ft_is_final0": same,
                     "cxx": cx, "replay_py": "不可比较" if outside else ("一致" if py_ok else "不一致"),
                     "gated_rec": r["gated"], "gated_cxx": int(c["gated"]), "lam_rec": c["lam_recorded"],
                     "lam_cxx": c["lam"], "unknown_fields": c["unknown_fields"]})
        bad += (cx_ok is False) + (py_ok is False) + (int(c["gated"]) != r["gated"])
    res = {"records": len(rows), "mismatches": bad, "outside": sum(1 for x in rows if x["outside"]), "rows": rows,
           "note": "ft 与最终菜单首位核对。置顶单列，第二阶段由 Python 回放核对。"}
    with open(os.path.join(a.out, "replay_check.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, ensure_ascii=False, indent=1)
    for x in rows:
        print(f"{x['id']:16s} C++:{x['cxx']:24s} replay.py:{x['replay_py']:4s} gated {x['gated_rec']}/{x['gated_cxx']} "
              f"ft==最终首位:{x['recorded_ft_is_final0']}")
    print(f"合成回放 {len(rows)} 条，不一致 {bad} 处，置顶单列 {res['outside']} 条；文件 {path}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
