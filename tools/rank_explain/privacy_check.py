#!/usr/bin/env python3
"""匿名输出检查：给定的输出文件里不能出现合成用例的任何候选文字、输入拼音或上文（逐个子串检查）。
退出状态：0 没有泄露；1 有泄露（列出文件与片段，不打印上下文）。"""
import argparse
import json
import sys


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cases", required=True)
    ap.add_argument("files", nargs="+")
    a = ap.parse_args()
    data = json.load(open(a.cases, encoding="utf-8"))
    secrets = set()
    for c in data["cases"]:
        secrets.add(c["input"])
        secrets.update(c.get("history") or [])
        for x in c["cands"]:
            secrets.add(x if isinstance(x, str) else x["text"])
        secrets.update(g["w"] for g in c.get("gen") or [])
        secrets.update(g["w"] for g in c.get("lattice") or [])
        for q, ws in (c.get("tails") or {}).items():
            secrets.add(q)
            secrets.update(ws)
    secrets = {s for s in secrets if len(s) >= 2}
    bad = 0
    for f in a.files:
        body = open(f, encoding="utf-8").read()
        hits = sorted(s for s in secrets if s in body)
        if hits:
            bad += 1
            print(f"泄露：{f} 含 {len(hits)} 个用例字符串")
        else:
            print(f"无泄露：{f}（检查 {len(secrets)} 个字符串）")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
