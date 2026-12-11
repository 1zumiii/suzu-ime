#!/usr/bin/env python3
"""路线二/三的离线原型：在 Lexicon::build_lattice 式的全拼词图上加“带代价的模糊音边”，量规模与一个无模型代理解码的效果。

只为估计规模和代价的作用，不是产品实现：
- 词图：输入里每个能切出合法音节的位置连音节边；词边 = 若干连续音节边组成、词库里有的词（每组读音留词频最高的 15 个，
  与 kLatticeKeepMax 相同；词长至多 8 字）。不做简拼与末尾前缀边（本原型只看全拼整句）。
- 模糊边：按音对把每个合法音节能被打成的模糊拼法建成“拼写 → (音节, 模糊)”表，输入里出现这些拼写时加一条带标记的音节边。
- 模式：exact（产品现状的 C++ 词图）；always（总是加模糊边）；ondemand（只有精确边到不了终点时才加）。
- 代理解码：一元词频 Viterbi，分数 = Σ ln P(词) − 每词 0.5 − c·模糊音节数。它只代表“词频”这一路信号，
  不能代表模型；真正的语境消歧要在本地用模型分重跑（见 local_harness.py）。

用法：python3 -I lattice_proto.py <cn_dicts_dir> <set.jsonl> [--n 600] [--seed 11]
"""
import glob
import json
import math
import os
import random
import re
import sys
import time
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rules import EXT_PAIRS, PROD_PAIRS, pair_rules, perturb, expand_spellings  # noqa: E402

KEEP = 15
MAX_CHARS = 8


def load_lexicon(d):
    groups = defaultdict(list)
    sylls = set()
    total = 0
    for p in sorted(glob.glob(os.path.join(d, "*.dict.yaml"))):
        body = False
        with open(p, encoding="utf-8") as f:
            for line in f:
                if not body:
                    body = line.strip() == "..."
                    continue
                if not line.strip() or line.startswith("#"):
                    continue
                a = line.rstrip("\n").split("\t")
                if len(a) < 2:
                    continue
                py = a[1].split()
                if not py or len(py) != len(a[0]) or len(py) > MAX_CHARS:
                    continue
                if not all(re.fullmatch(r"[a-z]+", s) for s in py):
                    continue
                w = int(a[2]) if len(a) >= 3 and a[2].strip().isdigit() else 0
                groups[tuple(py)].append((w, a[0]))
                sylls.update(py)
                total += w
    lat = {}
    for k, v in groups.items():
        v.sort(key=lambda x: -x[0])
        seen, out = set(), []
        for w, t in v:
            if t in seen:
                continue
            seen.add(t)
            out.append((w, t))
            if len(out) >= KEEP:
                break
        lat[k] = out
    return lat, sylls, max(total, 1)


def spelling_table(sylls, pairs):
    """拼写 → [(音节, 是否模糊)]；精确拼写也在表里。"""
    rules = pair_rules(pairs, "derive") if pairs else []
    tab = defaultdict(list)
    for s in sylls:
        for sp, _ in expand_spellings(s, rules).items():
            tab[sp].append((s, sp != s))
    return tab


def syl_edges(inp, tab, fuzzy):
    n = len(inp)
    ed = [[] for _ in range(n)]
    for u in range(n):
        for ln in range(1, min(7, n - u) + 1):
            for syl, fz in tab.get(inp[u:u + ln], ()):
                if fz and not fuzzy:
                    continue
                ed[u].append((u + ln, syl, fz))
    return ed


def reach(ed, n):
    fwd = [False] * (n + 1)
    fwd[0] = True
    for u in range(n):
        if fwd[u]:
            for v, _, _ in ed[u]:
                fwd[v] = True
    bwd = [False] * (n + 1)
    bwd[n] = True
    for u in range(n - 1, -1, -1):
        bwd[u] = any(bwd[v] for v, _, _ in ed[u])
    return fwd, bwd


def build(inp, tab, mode):
    n = len(inp)
    ed = syl_edges(inp, tab, mode == "always")
    fwd, bwd = reach(ed, n)
    used_fuzzy = mode == "always"
    if mode == "ondemand" and not fwd[n]:
        ed = syl_edges(inp, tab, True)
        fwd, bwd = reach(ed, n)
        used_fuzzy = True
    return ed, fwd, bwd, used_fuzzy


def word_edges(ed, fwd, bwd, n, lat):
    """从每个可达位置沿音节边走 1..8 个音节，组成词库里有的词边（只留落在起点可达、终点能到头的边）。"""
    out = defaultdict(list)   # u -> [(v, text, weight, n_fuzzy)]
    for u in range(n):
        if not fwd[u]:
            continue
        stack = [(u, (), 0)]
        while stack:
            p, syls, nf = stack.pop()
            if syls:
                for w, t in lat.get(syls, ()):
                    if bwd[p]:
                        out[u].append((p, t, w, nf))
            if len(syls) >= MAX_CHARS or p >= n:
                continue
            for v, s, fz in ed[p]:
                k = syls + (s,)
                # 剪掉词库里没有前缀的音节串（真实实现用前缀索引；这里粗略用“已有键或可能是更长键的前缀”判断）
                stack.append((v, k, nf + fz))
    return out


def count_paths(ed, n):
    c = [0] * (n + 1)
    c[0] = 1
    for u in range(n):
        if c[u]:
            for v, _, _ in ed[u]:
                c[v] += c[u]
    return c[n]


def viterbi(we, n, total, cost):
    best = [(-math.inf, None)] * (n + 1)
    best[0] = (0.0, None)
    for u in range(n):
        if best[u][0] == -math.inf:
            continue
        for v, t, w, nf in we.get(u, ()):
            s = best[u][0] + math.log((w + 1) / total) - 0.5 - cost * nf
            if s > best[v][0]:
                best[v] = (s, (u, t))
    if best[n][1] is None:
        return None
    out, p = [], n
    while p > 0:
        u, t = best[p][1]
        out.append(t)
        p = u
    return "".join(reversed(out))


def make_sentences(items, n, seed):
    words = {}
    for it in items:
        if it["kind"] == "full" and 2 <= len(it["w"]) <= 4:
            words[it["w"]] = it["py"].split()
    keys = sorted(words)
    rnd = random.Random(seed)
    out = []
    while len(out) < n:
        k = rnd.randint(2, 4)
        ws = [rnd.choice(keys) for _ in range(k)]
        text = "".join(ws)
        if not 6 <= len(text) <= 12:
            continue
        py = [s for w in ws for s in words[w]]
        out.append((text, py))
    return out


def perturb_sentence(py, pairs, rnd):
    idx = list(range(len(py)))
    rnd.shuffle(idx)
    for i in idx:
        ps = list(pairs)
        rnd.shuffle(ps)
        for p in ps:
            q = perturb(py[i], p, rnd.randint(0, 1))
            if q and q != py[i]:
                return py[:i] + [q] + py[i + 1:], p
    return None, None


def main():
    args = sys.argv[1:]
    n_sent, seed = 600, 11
    if "--n" in args:
        n_sent = int(args[args.index("--n") + 1])
    if "--seed" in args:
        seed = int(args[args.index("--seed") + 1])
    t0 = time.time()
    lat, sylls, total = load_lexicon(args[0])
    print(f"词图词组 {len(lat)} 个，音节 {len(sylls)} 个，读入 {time.time() - t0:.1f}s")
    items = [json.loads(l) for l in open(args[1], encoding="utf-8")]
    sents = make_sentences(items, n_sent, seed)
    rnd = random.Random(seed + 1)
    tabs = {"exact": spelling_table(sylls, []), "p6": spelling_table(sylls, PROD_PAIRS),
            "p11": spelling_table(sylls, EXT_PAIRS)}
    print("拼写表大小：", {k: len(v) for k, v in tabs.items()})
    configs = [("exact", "exact", "exact"), ("p6-always", "p6", "always"), ("p6-ondemand", "p6", "ondemand"),
               ("p11-always", "p11", "always")]
    costs = [0, 1, 2, 3, 5, 8]
    rows = {}
    for name, tk, mode in configs:
        r = defaultdict(float)
        for text, py in sents:
            for kind in ("clean", "fz"):
                if kind == "clean":
                    inp_py = py
                else:
                    inp_py, _ = perturb_sentence(py, PROD_PAIRS, rnd)
                    if inp_py is None:
                        continue
                inp = "".join(inp_py)
                t1 = time.perf_counter()
                ed, fwd, bwd, used = build(inp, tabs[tk], mode if tk != "exact" else "exact")
                we = word_edges(ed, fwd, bwd, len(inp), lat) if fwd[len(inp)] else {}
                dt = time.perf_counter() - t1
                r[f"{kind}_n"] += 1
                r[f"{kind}_reach"] += fwd[len(inp)]
                r[f"{kind}_used_fuzzy"] += used
                r[f"{kind}_syl_edges"] += sum(len(x) for x in ed)
                r[f"{kind}_word_edges"] += sum(len(x) for x in we.values())
                r[f"{kind}_paths"] += min(count_paths(ed, len(inp)), 10 ** 6)
                r[f"{kind}_build_ms"] += dt * 1000
                gold_in = any(t == text for t in [viterbi(we, len(inp), total, 99)]) if we else False
                for c in costs:
                    dec = viterbi(we, len(inp), total, c) if we else None
                    r[f"{kind}_dec_ok_c{c}"] += dec == text
                del gold_in
        rows[name] = r
    print()
    print("配置         输入  到终点%  用了模糊边%  音节边/句  词边/句  切分路径/句  构图ms/句(Python)")
    for name, r in rows.items():
        for kind in ("clean", "fz"):
            n = r[f"{kind}_n"]
            print(f"{name:12} {kind:5} {100 * r[f'{kind}_reach'] / n:7.1f} {100 * r[f'{kind}_used_fuzzy'] / n:10.1f} "
                  f"{r[f'{kind}_syl_edges'] / n:9.1f} {r[f'{kind}_word_edges'] / n:8.1f} {r[f'{kind}_paths'] / n:11.1f} "
                  f"{r[f'{kind}_build_ms'] / n:10.2f}")
    print()
    print("代理解码（一元词频 Viterbi）整句全对率，按模糊音节代价 c：")
    print("配置         输入  " + "  ".join(f"c={c:<3}" for c in costs))
    for name, r in rows.items():
        for kind in ("clean", "fz"):
            n = r[f"{kind}_n"]
            print(f"{name:12} {kind:5} " + "  ".join(f"{100 * r[f'{kind}_dec_ok_c{c}'] / n:5.1f}" for c in costs))


if __name__ == "__main__":
    main()
