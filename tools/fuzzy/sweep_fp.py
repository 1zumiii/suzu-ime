#!/usr/bin/env python3
"""扫 fp（模糊音扣分）：λ=0 时，看模糊恢复首选率与正常输入相对 base 的首选损失怎样随 fp 变化。
用法：python3 -I sweep_fp.py <data_dir> <variant> [fp...]"""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from eval_fuzzy import full_group, load_out, rank_of, suzu_order  # noqa: E402


def main():
    d, v = sys.argv[1], sys.argv[2]
    fps = [float(x) for x in sys.argv[3:]] or [0, 0.25, 0.5, 0.7, 1, 1.5, 2, 3]
    items = [json.loads(l) for l in open(os.path.join(d, "set.jsonl"), encoding="utf-8")]
    o, b = load_out(os.path.join(d, f"out_{v}.jsonl")), load_out(os.path.join(d, "out_base.jsonl"))
    print(f"variant={v}")
    print("fp    模糊首选(词) 模糊首选(字) 全拼失首 混拼失首 简拼失首 全拼单字失首")
    for fp in fps:
        c = {}
        for it in items:
            inp, w, kind = it["in"], it["w"], it["kind"]
            size = "char" if len(w) == 1 else "word"
            g = full_group(inp, o[inp]["c"])
            s, _ = suzu_order(inp, g, fp=fp)
            if kind.startswith("fz:"):
                key = ("fz", size)
                c.setdefault(key, [0, 0])
                c[key][0] += rank_of(w, s) == 1
                c[key][1] += 1
            else:
                bs, _ = suzu_order(inp, full_group(inp, b[inp]["c"]), fp=fp)
                key = (kind, size)
                c.setdefault(key, [0, 0])
                c[key][0] += rank_of(w, bs) == 1 and rank_of(w, s) != 1
                c[key][1] += 1
        p = lambda k: 100.0 * c[k][0] / c[k][1] if k in c else float("nan")
        print(f"{fp:<5} {p(('fz','word')):10.1f} {p(('fz','char')):10.1f} {p(('full','word')):8.2f} "
              f"{p(('mixed','word')):8.2f} {p(('abbr','word')):8.2f} {p(('full','char')):8.2f}")


if __name__ == "__main__":
    main()
