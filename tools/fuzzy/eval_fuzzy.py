#!/usr/bin/env python3
"""离线评测：把 rime_probe 的输出与合成集 set.jsonl 对齐，统计各变体的模糊音恢复、正常输入误伤、窗口覆盖与延迟。

用法：python3 -I eval_fuzzy.py <data_dir> [variants...] [--json out.json]
data_dir 里要有 set.jsonl 与 out_<variant>.jsonl。

“Suzu λ=0” 一列模拟没有模型分时的统一排序：取与输入等长的候选组前 10 个（整句组 16 个），
分数 = -0.05*ln(r) - fp*fz，稳定排序后看首选。没有词频、个人词频和模型分，所以只反映拼写惩罚本身。
"""
import json
import math
import os
import statistics
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rules import fuzzy_raw  # noqa: E402


def has_han(s):
    return any("㐀" <= ch <= "鿿" or "\U00020000" <= ch <= "\U0002ffff" for ch in s)


def full_group(inp, cands):
    """与 rerank_filter.cpp 一致：只取结束位置等于输入长度、含汉字的候选。"""
    return [c for c in cands if c[3] == len(inp) and has_han(c[0])]


def window(group):
    k = 16 if group and group[0][4] == "sentence" else 10
    return group[:k]


def suzu_order(inp, group, fp=3.0, alpha=0.05):
    win = window(group)
    sc = []
    for r, c in enumerate(win, 1):
        fz = fuzzy_raw(c[1], inp[c[2]:c[3]])
        sc.append((-alpha * math.log(r) - fp * (1.0 if fz else 0.0), -r, c, fz))
    sc.sort(key=lambda x: (x[0], x[1]), reverse=True)
    return [x[2] for x in sc] + group[len(win):], [x[3] for x in sc]


def rank_of(w, cands):
    for i, c in enumerate(cands, 1):
        if c[0] == w:
            return i
    return None


def load_out(path):
    m = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            o = json.loads(line)
            m[o["in"]] = o
    return m


def pct(xs, p):
    if not xs:
        return float("nan")
    xs = sorted(xs)
    k = min(len(xs) - 1, max(0, int(round(p / 100.0 * (len(xs) - 1)))))
    return xs[k]


def main():
    args = sys.argv[1:]
    jout = None
    if "--json" in args:
        i = args.index("--json")
        jout = args[i + 1]
        del args[i:i + 2]
    d = args[0]
    variants = args[1:] or ["base", "prod", "d6", "z6", "dext", "zext"]
    items = [json.loads(l) for l in open(os.path.join(d, "set.jsonl"), encoding="utf-8")]
    outs = {v: load_out(os.path.join(d, f"out_{v}.jsonl")) for v in variants}
    base = outs.get("base")

    res = {}
    for v in variants:
        o = outs[v]
        agg = defaultdict(lambda: defaultdict(float))
        fzshare = []
        for it in items:
            inp, w = it["in"], it["w"]
            kind = it["kind"]
            size = "char" if len(w) == 1 else "word"
            r = o.get(inp)
            if r is None:
                continue
            g = full_group(inp, r["c"])
            rk = rank_of(w, g)
            sord, sfz = suzu_order(inp, g)
            srk = rank_of(w, sord)
            keys = [(kind, size), (kind, "all")]
            if kind.startswith("fz:"):
                keys += [("fz", size), ("fz", "all")]
            for k in keys:
                a = agg[k]
                a["n"] += 1
                a["top1"] += rk == 1
                a["top3"] += rk is not None and rk <= 3
                a["win"] += rk is not None and rk <= len(window(g))
                a["found"] += rk is not None
                a["s_top1"] += srk == 1
                a["s_top3"] += srk is not None and srk <= 3
                a["gsize"] += len(g)
                if base is not None and v != "base" and not kind.startswith("fz:"):
                    bg = full_group(inp, base[inp]["c"])
                    brk = rank_of(w, bg)
                    bs, _ = suzu_order(inp, bg)
                    bsrk = rank_of(w, bs)
                    a["h_top1_lost"] += brk == 1 and rk != 1
                    a["h_win_lost"] += (brk is not None and brk <= len(window(bg))) and not (
                        rk is not None and rk <= len(window(g)))
                    a["h_rank_worse"] += brk is not None and (rk is None or rk > brk)
                    a["h_s_top1_lost"] += bsrk == 1 and srk != 1
                    a["h_first_changed"] += bool(bg) and bool(g) and bg[0][0] != g[0][0]
            if not kind.startswith("fz:"):
                win = window(g)
                if win:
                    fzshare.append(sum(1 for c in win if fuzzy_raw(c[1], inp[c[2]:c[3]])) / len(win))
        us = [x["us"] for x in o.values()]
        nprep = [x.get("n", 0) for x in o.values()]
        res[v] = {
            "agg": {f"{k[0]}|{k[1]}": dict(a) for k, a in agg.items()},
            "lat_us": {"median": statistics.median(us), "p95": pct(us, 95), "p99": pct(us, 99),
                       "mean": statistics.mean(us), "max": max(us)},
            "prepared_mean": statistics.mean(nprep),
            "clean_fuzzy_share_win": statistics.mean(fzshare) if fzshare else 0.0,
        }

    def f(a, k):
        return 100.0 * a.get(k, 0) / a["n"] if a.get("n") else float("nan")

    print("== 恢复率（模糊扰动输入，目标在等长组中的位置；S1 = Suzu λ=0 fp=3 重排后首选）==")
    kinds = sorted({k for v in variants for k in res[v]["agg"] if k.startswith("fz")})
    for k in kinds:
        row = [k.ljust(18)]
        for v in variants:
            a = res[v]["agg"].get(k)
            if not a:
                row.append(f"{v}:-")
                continue
            row.append(f"{v}: n={int(a['n'])} T1={f(a,'top1'):5.1f} T3={f(a,'top3'):5.1f} "
                       f"W={f(a,'win'):5.1f} S1={f(a,'s_top1'):5.1f}")
        print(" | ".join(row))
    print()
    print("== 正常输入（全拼/简拼/混拼）首选与相对 base 的误伤 ==")
    for k in sorted(k for k in res[variants[0]]["agg"] if not k.startswith("fz")):
        row = [k.ljust(12)]
        for v in variants:
            a = res[v]["agg"].get(k, {})
            if not a:
                continue
            s = f"{v}: T1={f(a,'top1'):5.1f} W={f(a,'win'):5.1f} S1={f(a,'s_top1'):5.1f}"
            if v != "base":
                s += (f" 失首={f(a,'h_top1_lost'):4.1f} 失窗={f(a,'h_win_lost'):4.1f} "
                      f"降位={f(a,'h_rank_worse'):4.1f} S失首={f(a,'h_s_top1_lost'):4.1f}")
            row.append(s)
        print(" | ".join(row))
    print()
    print("== 搜索规模与延迟（rime_probe，单次 Prepare(30)，含首次部署尖峰）==")
    for v in variants:
        r = res[v]
        print(f"{v}: 等长组均值={r['agg'].get('full|all', {}).get('gsize', 0) / max(1, r['agg'].get('full|all', {}).get('n', 1)):.1f} "
              f"正常输入窗口内模糊候选占比={100 * r['clean_fuzzy_share_win']:.1f}% "
              f"延迟us 中位={r['lat_us']['median']} p95={r['lat_us']['p95']} p99={r['lat_us']['p99']} max={r['lat_us']['max']}")
    if jout:
        with open(jout, "w", encoding="utf-8") as fo:
            json.dump(res, fo, ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
