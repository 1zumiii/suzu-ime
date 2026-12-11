#!/usr/bin/env python3
"""从公开词库合成模糊音评测集（不读任何冻结验收集、不读个人数据）。

词条取白霜包的 8105（单字）与 base（词），按词频取高频项，固定随机种子。每个词条生成：
  full      全拼（正常输入）
  abbr      简拼（每字取声母，zh/ch/sh 整体）
  mixed     首字全拼、其余简拼
  fz:<音对>:<方向>  按某个音对把全拼里所有能改的音节都改掉（模拟固定口音的用户，同一音对在一个词里一致地混淆）
只保留改写后与原输入不同的项。输出 JSON 行：{"id","w","py","kind","in"}。

用法：python3 -I make_sets.py <白霜 cn_dicts 目录> <输出.jsonl> [--words 3000] [--chars 600] [--seed 7]
"""
import argparse
import json
import os
import random
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rules  # noqa: E402

HAN = re.compile(r"[一-鿿]+")


def read_dict(path):
    out = []
    body = False
    for ln in open(path, encoding="utf-8"):
        ln = ln.rstrip("\n").rstrip("\r")
        if not body:
            if ln.startswith("..."):
                body = True
            continue
        if not ln or ln.startswith("#"):
            continue
        p = ln.split("\t")
        if len(p) >= 3 and re.fullmatch(r"[a-z ]+", p[1]) and p[2].isdigit():
            out.append((p[0], p[1].split(" "), int(p[2])))
    return out


def initials(py):
    return "".join(s[:2] if s[:2] in ("zh", "ch", "sh") else s[0] for s in py)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cn_dicts")
    ap.add_argument("out")
    ap.add_argument("--words", type=int, default=3000)
    ap.add_argument("--chars", type=int, default=600)
    ap.add_argument("--seed", type=int, default=7)
    a = ap.parse_args()
    random.seed(a.seed)
    chars = [(w, py, wt) for w, py, wt in read_dict(os.path.join(a.cn_dicts, "8105.dict.yaml"))
             if HAN.fullmatch(w) and len(w) == 1 and len(py) == 1]
    words = [(w, py, wt) for w, py, wt in read_dict(os.path.join(a.cn_dicts, "base.dict.yaml"))
             if HAN.fullmatch(w) and len(py) == len(w) and 2 <= len(w) <= 4]

    def top(items, n):
        items = sorted(items, key=lambda x: -x[2])
        seen, res = set(), []
        for w, py, wt in items:
            if w in seen:
                continue
            seen.add(w)
            res.append((w, py))
            if len(res) >= n:
                break
        return res

    sel = top(chars, a.chars) + top(words, a.words)
    random.shuffle(sel)
    n = 0
    with open(a.out, "w", encoding="utf-8") as f:
        for i, (w, py) in enumerate(sel):
            base = {"id": i, "w": w, "py": " ".join(py)}

            def emit(kind, inp):
                nonlocal n
                f.write(json.dumps(dict(base, kind=kind, **{"in": inp}), ensure_ascii=False) + "\n")
                n += 1

            emit("full", "".join(py))
            if len(py) >= 2:
                emit("abbr", initials(py))
                emit("mixed", py[0] + initials(py[1:]))
            for pair in rules.PAIRS:
                for d in range(len(rules.PAIRS[pair][1])):
                    alt = [rules.perturb(s, pair, d) or s for s in py]
                    if alt != py:
                        emit("fz:%s:%d" % (pair, d), "".join(alt))
    print("%d 个词条，%d 条输入" % (len(sel), n), file=sys.stderr)


if __name__ == "__main__":
    main()
