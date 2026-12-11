#!/usr/bin/env python3
"""频率感知的模糊扣分（噪声信道）在 λ=0 下的上限估计。

把 fz 扣分看作 -ln P(按模糊拼法输入 | 词)，再加词频先验 beta*ln(1+weight)：
  分数 = -alpha*ln(r) + beta*ln(1+w) - fp*fz
beta=0 就是产品现状（fp=3 时等于“精确优先”硬分区）。词频取 Rime 词库原始权重（同词多读音取最大），
这是离线近似：产品里对应的是 beta·ln(1+dw)，dw 来自模型词频表，默认 beta=0。
用法：python3 -I noisy_channel.py <data_dir> <cn_dicts_dir> <variant>"""
import glob
import json
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from eval_fuzzy import full_group, load_out, rank_of, window  # noqa: E402
from rules import fuzzy_raw  # noqa: E402


def load_weights(d):
    w = {}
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
                if len(a) >= 3 and a[2].strip().isdigit():
                    w[a[0]] = max(w.get(a[0], 0), int(a[2]))
    return w


def order(inp, g, W, beta, fp, alpha=0.05):
    win = window(g)
    sc = []
    for r, c in enumerate(win, 1):
        fz = fuzzy_raw(c[1], inp[c[2]:c[3]])
        sc.append((-alpha * math.log(r) + beta * math.log(1 + W.get(c[0], 0)) - fp * fz, -r, c))
    sc.sort(key=lambda x: (x[0], x[1]), reverse=True)
    return [x[2] for x in sc] + g[len(win):]


def main():
    d, dd, v = sys.argv[1:4]
    W = load_weights(dd)
    items = [json.loads(l) for l in open(os.path.join(d, "set.jsonl"), encoding="utf-8")]
    o, b = load_out(os.path.join(d, f"out_{v}.jsonl")), load_out(os.path.join(d, "out_base.jsonl"))
    print(f"variant={v} 词频条目={len(W)}")
    print("beta  fp   模糊首选(词) 模糊首选(字) 全拼失首(词) 混拼失首 全拼失首(字)  [失首=相对同参数 base 的首选损失]")
    for beta, fp in [(0, 3), (0.5, 1), (0.5, 2), (0.5, 3), (1, 1), (1, 2), (1, 3), (1, 4), (1, 5)]:
        c = {}
        for it in items:
            inp, w, kind = it["in"], it["w"], it["kind"]
            size = "char" if len(w) == 1 else "word"
            s = order(inp, full_group(inp, o[inp]["c"]), W, beta, fp)
            if kind.startswith("fz:"):
                k = ("fz", size)
                c.setdefault(k, [0, 0])
                c[k][0] += rank_of(w, s) == 1
            else:
                bs = order(inp, full_group(inp, b[inp]["c"]), W, beta, fp)
                k = (kind, size)
                c.setdefault(k, [0, 0])
                c[k][0] += rank_of(w, bs) == 1 and rank_of(w, s) != 1
            c[k][1] += 1
        p = lambda k: 100.0 * c[k][0] / c[k][1]
        print(f"{beta:<5} {fp:<4} {p(('fz','word')):10.1f} {p(('fz','char')):10.1f} {p(('full','word')):10.2f} "
              f"{p(('mixed','word')):8.2f} {p(('full','char')):10.2f}")


if __name__ == "__main__":
    main()
