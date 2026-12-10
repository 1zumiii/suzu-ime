#!/usr/bin/env python3
"""汇总 select_stats.tsv（纯数字的选词统计）：重排前后“被选中的是第一位”的比例等。
用法：python3 -I tools/select_stats_report.py <select_stats.tsv> [更多文件…]
列：时间戳, AI 开关, 模型(q|s), 输入字母数, 候选数, 原顺序位次, 最终顺序位次, 上文档(0 空 1 短 2 中 3 长), 候选字数, 候选类型, 缓存标记,
    以及（14 列版本起）margin×10, 是否被门控, 模型首位的原位次，（15 列版本起）方案名，（16 列版本起）词库目录，
    （18 列版本起）AI 是否改了首选, 选中的是否是不用模型时的首选（两列都是 0/1，没走统一排序时为 -）"""
import sys
from collections import Counter, defaultdict

rows = []
for p in sys.argv[1:]:
    for line in open(p, encoding="utf-8"):
        f = line.rstrip("\n").split("\t")
        if len(f) in (11, 14, 15, 16, 18) and f[0].isdigit():
            r = dict(ts=int(f[0]), ai=int(f[1]), model=f[2], inlen=int(f[3]), n=int(f[4]),
                     o=int(f[5]), f=int(f[6]), ctx=int(f[7]), clen=int(f[8]), typ=f[9], s1=f[10],
                     mg=None, gated=0, mtop=0, schema="（未记录）", iv=None, cb=None)
            if len(f) >= 14:
                r["mg"] = None if f[11] == "-" else int(f[11]) / 10.0
                r["gated"], r["mtop"] = int(f[12]), int(f[13])
            if len(f) >= 15:
                r["schema"] = f[14]
            if len(f) >= 16 and f[15] != "-":
                r["schema"] = f"{f[14]}/{f[15]}"   # 同一方案换了词库包时分开统计
            if len(f) >= 18 and f[16] != "-":
                r["iv"], r["cb"] = int(f[16]), int(f[17])
            rows.append(r)
if not rows:
    sys.exit("没有可用的记录")


def pct(a, b):
    return f"{100*a/b:.1f}%" if b else "-"


def block(title, rs):
    # 只统计“重排确实参与了”的记录：AI 开、有候选数、原顺序位次已知
    ran = [r for r in rs if r["ai"] == 1 and r["n"] > 1 and r["o"] > 0 and not r["s1"].startswith("skip")]
    off = [r for r in rs if r["ai"] == 0]
    print(f"\n## {title}（共 {len(rs)} 次选词）")
    if off:
        print(f"- AI 关：选中第一位 {pct(sum(r['f']==1 for r in off), len(off))}（{len(off)} 次）")
    if ran:
        o1 = sum(r["o"] == 1 for r in ran)
        f1 = sum(r["f"] == 1 for r in ran)
        better = sum(r["o"] != 1 and r["f"] == 1 for r in ran)
        worse = sum(r["o"] == 1 and r["f"] != 1 for r in ran)
        print(f"- AI 开且重排参与（{len(ran)} 次）：原顺序第一位被选中 {pct(o1, len(ran))} → 重排后第一位被选中 {pct(f1, len(ran))}")
        print(f"  重排救回 {better} 次（原来不是第一位、重排后是），帮倒忙 {worse} 次（原来是第一位、重排后不是）")
        sel_pos = Counter(min(r["f"], 6) for r in ran)
        print("  重排后所选位次分布：" + "，".join(f"第{k}位 {pct(v, len(ran))}" for k, v in sorted(sel_pos.items())))
    skipped = [r for r in rs if r["ai"] == 1 and (r["n"] <= 1 or r["s1"].startswith("skip") or r["o"] == 0)]
    if skipped:
        print(f"- AI 开但重排未参与（上文不足、候选太少、被跳过等）：{len(skipped)} 次，其中选中第一位 {pct(sum(r['f']==1 for r in skipped), len(skipped))}")


def gate_report(rs):
    """门控校准：模型首位和 Rime 原首位不同的那些选词里，按 margin 分桶，看用户选了模型首位还是原首位。
    选了模型首位 = 模型对；选了原首位 = 模型错；选了别的 = 都不对。据此挑 gate_margin：门槛以下模型对的比例低于一半就该门控。"""
    ev = [r for r in rs if r["ai"] == 1 and r["mg"] is not None and r["mtop"] > 1 and r["o"] > 0]
    if not ev:
        return
    print(f"\n## 门控校准（模型首位 ≠ Rime 原首位的 {len(ev)} 次选词）")
    edges = [(-99, 0.3), (0.3, 0.6), (0.6, 1.0), (1.0, 2.0), (2.0, 99)]
    print("| margin 区间 | 次数 | 选了模型首位 | 选了原首位 | 选了别的 |")
    print("|---|---|---|---|---|")
    for lo, hi in edges:
        b = [r for r in ev if lo <= r["mg"] < hi]
        if not b:
            continue
        m = sum(r["o"] == r["mtop"] for r in b)
        o1 = sum(r["o"] == 1 for r in b)
        print(f"| {lo:g} 到 {hi:g} | {len(b)} | {pct(m, len(b))} | {pct(o1, len(b))} | {pct(len(b) - m - o1, len(b))} |")
    g = [r for r in rs if r["gated"] == 1]
    if g:
        print(f"门控实际拦下 {len(g)} 次（保持了 Rime 原顺序），其中用户选了原首位 {pct(sum(r['o'] == 1 for r in g), len(g))}")


def schema_compare(rs):
    """按方案与 AI 开关分组，比较选词的体感指标：首选率、平均位次、翻页率（选在第 6 位及以后）。
    位次取最终顺序，已包含词库、语法模型、AI 与个人习惯。每组至少 300 次选词再下结论。"""
    groups = defaultdict(list)
    for r in rs:
        groups[(r["schema"], r["ai"])].append(r)
    if len({k[0] for k in groups}) < 2:
        return
    print("\n## 按方案对比（最终顺序里被选中的位次）")
    print("| 方案 | AI | 选词次数 | 首选率 | 平均位次 | 翻页率 |")
    print("|---|---|---|---|---|---|")
    for (sid, ai), g in sorted(groups.items()):
        print(f"| {sid} | {'开' if ai else '关'} | {len(g)} | {pct(sum(r['f'] == 1 for r in g), len(g))} | "
              f"{sum(r['f'] for r in g) / len(g):.2f} | {pct(sum(r['f'] > 5 for r in g), len(g))} |")


def intervention_report(title, rs):
    """AI 干预六项指标。以用户选中的词为准：A = 最终首选，B = 同一次不用模型时的首选（与 ◇ 的判定一致）。
    干预 = A != B；正向 = 干预且选了 A；负向 = 干预且选了 B；无效 = 干预且两个都没选（错改错）。
    干预率、正向、负向、无效、净贡献的分母都是有记录的选词次数；干预精准率的分母是干预次数。
    净贡献 = 正向 − 负向，即选中首选的比例因 AI 改首选而变化了多少。"""
    ev = [r for r in rs if r["ai"] == 1 and r["iv"] is not None]
    if not ev:
        return
    n = len(ev)
    iv = [r for r in ev if r["iv"] == 1]
    pos = sum(r["f"] == 1 for r in iv)
    neg = sum(r["cb"] == 1 for r in iv)
    print(f"\n## AI 干预（{title}，{n} 次选词）")
    print("| 干预率 | 干预精准率 | 正向修正率 | 负向修正率 | 无效干预率 | 净贡献率 |")
    print("|---|---|---|---|---|---|")
    print(f"| {pct(len(iv), n)} | {pct(pos, len(iv))} | {pct(pos, n)} | {pct(neg, n)} | {pct(len(iv) - pos - neg, n)} | "
          f"{100 * (pos - neg) / n:+.1f}pp |")


block("全部", rows)
schema_compare(rows)
gate_report(rows)
intervention_report("全部", rows)
for lo, hi, name in [(1, 3, "输入 1~3 个字母"), (4, 6, "输入 4~6 个字母"), (7, 99, "输入 7 个字母以上")]:
    rs = [r for r in rows if lo <= r["inlen"] <= hi and r["iv"] is not None]
    if rs and len(rs) < sum(r["iv"] is not None for r in rows):
        intervention_report(name, rs)
models = defaultdict(list)
for r in rows:
    models[r["model"]].append(r)
if len(models) > 1:
    for m, rs in models.items():
        block({"q": "Qwen 0.8B（旧记录）", "s": "Suzu", "-": "模型未知"}.get(m, m), rs)
for lo, hi, name in [(1, 3, "输入 1~3 个字母"), (4, 6, "输入 4~6 个字母"), (7, 99, "输入 7 个字母以上")]:
    rs = [r for r in rows if lo <= r["inlen"] <= hi]
    if rs:
        block(name, rs)
for c, name in enumerate(["上文为空", "上文 1~2 字", "上文 3~9 字", "上文 10 字以上"]):
    rs = [r for r in rows if r["ctx"] == c]
    if rs:
        block(name, rs)
