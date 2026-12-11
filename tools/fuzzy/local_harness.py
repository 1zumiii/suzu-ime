#!/usr/bin/env python3
"""本地评测脚手架：带上文的模糊音评测，模型分在本机用 suzu_rescore（单模型）或 cpp/rescore_fused.cpp（Syzygy）算。

云端没有模型，这里只把数据准备、打分请求导出、统一排序重算写好；数字要在本机跑出来。
流程（每个变体各跑一遍 rime_probe，base 必须有，用来算正常输入误伤）：

  1. make-ctx：从一份独立开发文本（每行一句，不要用冻结验收集）里抽目标词与上文，生成正常与模糊扰动输入
       python3 -I local_harness.py make-ctx --text dev.txt --dicts <cn_dicts> --out ctx.jsonl [--max 3000]
  2. inputs：导出 rime_probe 的输入
       python3 -I local_harness.py inputs --ctx ctx.jsonl --out inputs.txt
       rime_probe <shared> <user> fz_prod 30 < inputs.txt > probe_prod.jsonl   （base 同理）
  3. export：按产品窗口（等长组前 10 个，整句 16 个）导出打分请求
       python3 -I local_harness.py export --ctx ctx.jsonl --probe probe_prod.jsonl --out req_prod.tsv
       suzu_rescore A.gguf A.vocab.txt < req_prod.tsv > sc_prod.txt
       （Syzygy：suzu_rescore_fused A.gguf A.vocab B.gguf B.vocab <weight_a>）
  4. rank：用 rank_unified.cpp 的公式重算排序（λ、fp、首位门控、可选词频项），扫 fp
       python3 -I local_harness.py rank --ctx ctx.jsonl --probe probe_prod.jsonl --scores sc_prod.txt \\
           --probe-base probe_base.jsonl --scores-base sc_base.txt [--fp 0,1,2,3] [--beta 0,1 --dicts <cn_dicts>]
     不给 --scores 时按 λ=0 计算（等于没有模型），可用来核对流程。

只读取、只写到 --out 指定的文件；不碰产品配置。
"""
import argparse
import json
import math
import os
import random
import re
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from eval_fuzzy import full_group, load_out, window  # noqa: E402
from rules import PAIRS, PROD_PAIRS, fuzzy_raw, perturb  # noqa: E402
from noisy_channel import load_weights  # noqa: E402

HAN = re.compile(r"[㐀-鿿]+")

# rank_unified.h 的默认值与 rime-suzu 的产品覆盖（alpha 0.05、top_gate 1.5、short_gate 2.5、nc_min_chars 6）
P = dict(alpha=0.05, beta=0.0, dw_unknown=3000, fp=3.0, lam_max=1.0, lam_ctx_full=4, lam_short=0.5,
         top_gate=1.5, short_chars=3, short_gate=2.5, nc_min_chars=6)


def load_readings(d):
    """词 → (拼音, 权重)，同词多读音取权重最大的。只收 1～4 字。"""
    import glob
    best = {}
    for p in glob.glob(os.path.join(d, "*.dict.yaml")):
        body = False
        with open(p, encoding="utf-8") as f:
            for line in f:
                if not body:
                    body = line.strip() == "..."
                    continue
                if not line.strip() or line.startswith("#"):
                    continue
                a = line.rstrip("\n").split("\t")
                if len(a) < 2 or not 1 <= len(a[0]) <= 4:
                    continue
                py = a[1].split()
                if len(py) != len(a[0]) or not all(re.fullmatch(r"[a-z]+", s) for s in py):
                    continue
                w = int(a[2]) if len(a) >= 3 and a[2].strip().isdigit() else 0
                if a[0] not in best or w > best[a[0]][1]:
                    best[a[0]] = (" ".join(py), w)
    return best


def fmm(run, lex, maxlen=4):
    i, out = 0, []
    while i < len(run):
        for ln in range(min(maxlen, len(run) - i), 0, -1):
            if run[i:i + ln] in lex:
                out.append((i, run[i:i + ln]))
                i += ln
                break
        else:
            i += 1
    return out


def cmd_make_ctx(a):
    lex = load_readings(a.dicts)
    rnd = random.Random(a.seed)
    pairs = a.pairs.split(",") if a.pairs else list(PAIRS)
    targets = []
    with open(a.text, encoding="utf-8") as f:
        for line in f:
            for m in HAN.finditer(line):
                run = m.group(0)
                left = line[:m.start()]
                for pos, w in fmm(run, lex):
                    ctx = (left + run[:pos])
                    if sum(1 for ch in ctx if "㐀" <= ch <= "鿿") < a.min_ctx:
                        continue
                    targets.append((ctx[-30:], w))
    rnd.shuffle(targets)
    seen, n, out = set(), 0, []
    for ctx, w in targets:
        if (ctx, w) in seen:
            continue
        seen.add((ctx, w))
        py = lex[w][0].split()
        base = {"id": n, "ctx": ctx, "w": w, "py": " ".join(py)}
        out.append(dict(base, kind="full", **{"in": "".join(py)}))
        for p in pairs:
            for d in (0, 1):
                q = [perturb(s, p, d) or s for s in py]
                if q != py:
                    out.append(dict(base, kind=f"fz:{p}:{d}", **{"in": "".join(q)}))
        n += 1
        if n >= a.max:
            break
    with open(a.out, "w", encoding="utf-8") as fo:
        for x in out:
            fo.write(json.dumps(x, ensure_ascii=False) + "\n")
    print(f"目标 {n} 个，输入 {len(out)} 条 → {a.out}")


def cmd_inputs(a):
    seen = []
    s = set()
    for l in open(a.ctx, encoding="utf-8"):
        x = json.loads(l)["in"]
        if x not in s:
            s.add(x)
            seen.append(x)
    with open(a.out, "w", encoding="utf-8") as fo:
        fo.write("\n".join(seen) + "\n")
    print(f"{len(seen)} 条输入 → {a.out}")


def cmd_export(a):
    probe = load_out(a.probe)
    n = 0
    with open(a.out, "w", encoding="utf-8") as fo:
        for l in open(a.ctx, encoding="utf-8"):
            x = json.loads(l)
            g = window(full_group(x["in"], probe[x["in"]]["c"]))
            fo.write(x["ctx"] + "\t" + "|".join(c[0] for c in g) + "\n")
            n += 1
    print(f"{n} 行打分请求 → {a.out}（行序与 ctx 文件相同）")


def han_count(s):
    return sum(1 for ch in s if "㐀" <= ch <= "鿿")


def unified_lam(hn, input_len, has_model, cc, p):
    if not has_model:
        return 0.0
    if hn < 2:
        if cc < 0 or p["nc_min_chars"] <= 0 or cc < p["nc_min_chars"]:
            return 0.0
        lam = p["lam_max"]
    else:
        lam = p["lam_max"] * min(1.0, (hn - 1) / max(1.0, p["lam_ctx_full"] - 1))
    if input_len <= 2:
        lam *= p["lam_short"]
    return lam


def order(x, g, sc, p, W):
    """返回 (排序后的候选文本, 每个候选的 fz, λ)。与 rank_unified.cpp 的 unified_order + unified_gate_top 相同（不含个人习惯项）。"""
    win = window(g)
    hn = min(han_count(x["ctx"]), 30)
    cc = len(g[0][0]) if g else 0
    has_model = sc is not None and len(sc) == len(win)
    lam = unified_lam(hn, len(x["in"]), has_model, cc, p)
    feats = []
    for r, c in enumerate(win, 1):
        fz = fuzzy_raw(c[1], x["in"][c[2]:c[3]])
        feats.append(dict(t=c[0], r=r, s=sc[r - 1] if has_model else None, fz=fz,
                          dw=W.get(c[0]) if W is not None else None))

    def total(f, lm):
        t = -p["alpha"] * math.log(f["r"])
        if p["beta"]:
            t += p["beta"] * math.log(1 + (f["dw"] if f["dw"] is not None else p["dw_unknown"]))
        if lm > 0:
            t += lm * (f["s"] - smax)
        if f["fz"]:
            t -= p["fp"]
        return t

    smax = max((f["s"] for f in feats if f["s"] is not None), default=0.0)
    srt = sorted(range(len(feats)), key=lambda i: (-total(feats[i], lam), feats[i]["r"]))
    if lam > 0 and srt:
        base = sorted(range(len(feats)), key=lambda i: (-total(feats[i], 0), feats[i]["r"]))[0]
        gate = p["short_gate"] if hn >= 2 and 0 <= cc <= p["short_chars"] else p["top_gate"]
        if srt[0] != base and not (feats[srt[0]]["s"] - feats[base]["s"] >= gate):
            srt.remove(base)
            srt.insert(0, base)
    return [feats[i]["t"] for i in srt], [feats[i]["fz"] for i in srt], lam, feats


def read_scores(path):
    out = []
    for l in open(path, encoding="utf-8"):
        l = l.strip()
        out.append(None if l == "skip" or not l else [float(v) for v in l.split("|")])
    return out


def cmd_rank(a):
    items = [json.loads(l) for l in open(a.ctx, encoding="utf-8")]
    probe, pb = load_out(a.probe), load_out(a.probe_base)
    sc = read_scores(a.scores) if a.scores else [None] * len(items)
    sb = read_scores(a.scores_base) if a.scores_base else [None] * len(items)
    W = load_weights(a.dicts) if a.dicts else None
    fps = [float(v) for v in a.fp.split(",")]
    betas = [float(v) for v in a.beta.split(",")]
    print("beta fp   | 模糊首选 | 全拼首选(变体) 全拼首选(base) 失首 | 平均λ | 模糊目标对最佳精确候选的 λ·Δs 中位")
    for beta in betas:
        for fp in fps:
            p = dict(P, fp=fp, beta=beta)
            c = defaultdict(lambda: [0, 0])
            lams, margins = [], []
            for x, s, s0 in zip(items, sc, sb):
                g = full_group(x["in"], probe[x["in"]]["c"])
                if not g:
                    continue
                o, fzv, lam, feats = order(x, g, s, p, W)
                lams.append(lam)
                if x["kind"].startswith("fz:"):
                    c["fz"][0] += bool(o) and o[0] == x["w"]
                    c["fz"][1] += 1
                    tf = [f for f in feats if f["t"] == x["w"]]
                    ex = [f for f in feats if not f["fz"] and f["s"] is not None]
                    if tf and tf[0]["fz"] and tf[0]["s"] is not None and ex and lam > 0:
                        margins.append(lam * (tf[0]["s"] - max(f["s"] for f in ex)))
                else:
                    gb = full_group(x["in"], pb[x["in"]]["c"])
                    ob = order(x, gb, s0, p, W)[0] if gb else []
                    ok_v = bool(o) and o[0] == x["w"]
                    ok_b = bool(ob) and ob[0] == x["w"]
                    c["full"][0] += ok_v
                    c["full_b"][0] += ok_b
                    c["lost"][0] += ok_b and not ok_v
                    for k in ("full", "full_b", "lost"):
                        c[k][1] += 1
            pc = lambda k: 100.0 * c[k][0] / c[k][1] if c[k][1] else float("nan")
            med = sorted(margins)[len(margins) // 2] if margins else float("nan")
            print(f"{beta:<4} {fp:<4} | {pc('fz'):7.1f} | {pc('full'):13.1f} {pc('full_b'):14.1f} {pc('lost'):5.2f} | "
                  f"{(sum(lams) / len(lams)) if lams else 0:5.2f} | {med:6.2f} (n={len(margins)})")


def main():
    ap = argparse.ArgumentParser()
    sp = ap.add_subparsers(dest="cmd", required=True)
    m = sp.add_parser("make-ctx")
    m.add_argument("--text", required=True)
    m.add_argument("--dicts", required=True)
    m.add_argument("--out", required=True)
    m.add_argument("--max", type=int, default=3000)
    m.add_argument("--min-ctx", type=int, default=4)
    m.add_argument("--pairs", default=",".join(PROD_PAIRS))
    m.add_argument("--seed", type=int, default=5)
    i = sp.add_parser("inputs")
    i.add_argument("--ctx", required=True)
    i.add_argument("--out", required=True)
    e = sp.add_parser("export")
    e.add_argument("--ctx", required=True)
    e.add_argument("--probe", required=True)
    e.add_argument("--out", required=True)
    r = sp.add_parser("rank")
    r.add_argument("--ctx", required=True)
    r.add_argument("--probe", required=True)
    r.add_argument("--probe-base", required=True)
    r.add_argument("--scores")
    r.add_argument("--scores-base")
    r.add_argument("--fp", default="0,0.5,1,2,3")
    r.add_argument("--beta", default="0")
    r.add_argument("--dicts")
    a = ap.parse_args()
    {"make-ctx": cmd_make_ctx, "inputs": cmd_inputs, "export": cmd_export, "rank": cmd_rank}[a.cmd](a)


if __name__ == "__main__":
    main()
