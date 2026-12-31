#!/usr/bin/env python3
"""离线回放：用本机的回放数据（select_replay.jsonl）换一套融合参数重新排序，比较首选命中率。只输出数字，可以直接贴出。

用法：
  python3 -I tools/replay.py <文件或目录>… [--anchor-rate 0.1] [--keep-revised] [--set 名=值 …]

回放数据记录了打分组里每个候选的模型分和各融合项的原始计数，重新排序不需要再跑模型。
排序逻辑与 core/logic/rerank_filter.cpp 一一对应（融合、门控、第二阶段、回填）；
“当时配置”只比较可回放的首位。打分后改写和旧记录中无法还原的组外首位分开报告，不参与命中率统计。

第二阶段拼出的候选无法离线重算：某个配置让第一阶段的首位变了时，这条记录的第二阶段结果未知，计入“第二阶段未知”，
不参与该配置的命中率。
--set 追加一个旧排序的自定义配置，例如 --set fb=0.5 --set cg=1（可用的名字见 PARAMS）；
--uset 追加一个统一排序的自定义配置，例如 --uset alpha=2 --uset lam_max=1.5（可用的名字见 U_DEFAULTS）。

统一排序（llm_rerank/ranker: unified，公式见 core/logic/rank_unified.cpp）可以用旧排序下记录的数据评估。
旧记录没有组内原名次与“最近用过”时，按当时的候选顺序近似，计入“近似”。
"""
import argparse
import math
import os
import sys
from collections import Counter, defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import corpus_io  # noqa: E402

# 融合参数：fb 会话词频、pg 个人词对、cg 纠错记忆、fp 模糊音扣分、gm/gms 门控（输入 3 个字母以上 / 1～2 个字母）、
# qa Rime quality 的系数（过滤器里没有这一项，回放用来复核词库先验）、s2 第二阶段（1 开 0 关）
PARAMS = ("fb", "pg", "cg", "fp", "gm", "gms", "qa", "s2")
NEG = float("-inf")


def fused(e, p):
    if e.get("wd") or e.get("s") is None:
        return NEG
    t = e["s"] + p["fb"] * math.log1p(e.get("fq", 0))
    t += p["pg"] * math.log1p(e.get("pr", 0)) if p["pg"] > 0 else 0
    t += p["cg"] * math.log1p(e.get("ch", 0)) if p["cg"] > 0 else 0
    if p["fp"] > 0 and e.get("fz"):
        t -= p["fp"]
    if p["qa"] and e.get("q") is not None:
        t += p["qa"] * e["q"]
    return t


def stage1(g, inp, p):
    """返回第一阶段排序后的打分组（与过滤器的融合排序和门控一致）。"""
    big = 1 << 30
    model = sorted(g, key=lambda e: e.get("mr") or big)
    arr = sorted(((fused(e, p), (e.get("mr") or big), e) for e in model), key=lambda x: (-x[0], x[1]))
    order = [x[2] for x in arr]
    first = g[0]          # 组内 Rime 原首位
    t0 = fused(first, p)
    if t0 > NEG and arr:
        need = p["gms"] if len(inp) <= 2 else p["gm"]
        margin = arr[0][0] - t0
        if need > 0 and order[0]["t"] != first["t"] and margin < need:
            remembered = p["cg"] > 0 and any(e.get("ch", 0) >= 1.0 for e in g)
            if not remembered:
                order = sorted(order, key=lambda e: g.index(e))
    return order


U_DEFAULTS = {"alpha": 0.05, "beta": 0, "dw_unknown": 3000, "mu": 0.6, "fb": 0, "pg": 1.5, "cg": 3.0, "fp": 3.0,
              "lam_max": 1.0, "lam_ctx_full": 4, "lam_short": 0.5, "top_gate": 1.5,
              "short_chars": 3, "short_gate": 2.5, "nc_min_chars": 6, "stick": 1.5, "qa": 5,
              "ba": 0.2, "bm": 0.02, "bs": 0.5, "pw": 0.8, "bw": 0.15}   # 与 UnifiedParams 的默认值一致，rank_explain/replay_check.py 核对


def han_count(t):
    """上文里的汉字数，与 rank_unified.lua 的 M.han_count 相同（λ 只数汉字）"""
    return sum(1 for c in t or "" if "\u4e00" <= c <= "\u9fff" or "\u3400" <= c <= "\u4dbf")


# rp["c"]：cv 为 2 起是送进模型前的完整上文（清洗后，最多约 129 字），cw 是模型实际用的窗口（字，0 为不知道）；
# 没有 cv 的旧记录只留末尾 30 字
def ctx_han(rp):
    """算 λ 用的上文汉字数。新记录有 hn（过滤器实际用的数，整段上文、最多 30），
    旧记录只能从 c（末 30 个字符）重算，上文末尾标点多时会比当时少。"""
    hn = rp.get("hn")
    return hn if isinstance(hn, int) else min(han_count(rp.get("c", "")), 30)


def u_lam(p, ctx_chars, input_len, use_model, cand_chars=None):
    """与 rank_unified.lua 的 M.lam 相同。cand_chars 不给时按旧规则：上文不足 2 个汉字一律为 0。"""
    if not use_model:
        return 0.0
    if ctx_chars < 2:
        need = p.get("nc_min_chars", 0)
        if cand_chars is None or need <= 0 or cand_chars < need:
            return 0.0
        lam = p["lam_max"]
    else:
        lam = p["lam_max"] * min(1.0, (ctx_chars - 1) / max(1, p["lam_ctx_full"] - 1))
    return lam * p["lam_short"] if input_len <= 2 else lam


def u_gate(p, ctx_chars, cand_chars):
    """与 rank_unified.lua 的 M.gate_for 相同。"""
    if ctx_chars >= 2 and cand_chars is not None and cand_chars <= p.get("short_chars", 0) and "short_gate" in p:
        return p["short_gate"]
    return p.get("top_gate", 0)


def cand_chars(rp, g):
    """组内候选的字数：新记录有 cc，旧记录取组内 Rime 原首位的字数。"""
    cc = rp.get("cc")
    if isinstance(cc, int):
        return cc
    first = min(g, key=lambda e: e.get("r", 1 << 30))
    return len(first["t"])


def u_fill_base(g, p):
    """与 rank_unified.cpp 的 fill_base 相同。只有不依赖 Rime 的核心才记基础分（b、bs），没有的组原样返回。"""
    have = [e for e in g if e.get("b") is not None]
    if not have:
        return g
    low = min(e["b"] for e in have)
    word = max((e["b"] for e in have if e.get("ty") != "sentence"), default=NEG)
    out = []
    for e in g:
        e = dict(e)
        if e.get("b") is None:
            e["b"], e["bs"] = low, 0
        if e.get("ty") == "sentence" and e.get("s") is not None and e["b"] < word:
            e["s"] -= p["bw"] * (word - e["b"])
        out.append(e)
    return out


def u_score(e, p, lam, smax):
    if e.get("wd") == 1:
        return NEG
    t = 0 if e.get("b") is not None and not p.get("rank_with_base") else -p["alpha"] * math.log(e["r"])
    if p["beta"]:
        dw = e.get("dw")
        t += p["beta"] * math.log1p(p["dw_unknown"] if dw is None else dw)
    if lam > 0:
        if e.get("s") is None:
            return NEG
        t += lam * (e["s"] - smax)
    t += (p["fb"] * math.log1p(e.get("fq", 0)) + p["pg"] * math.log1p(e.get("pr", 0))
          + p["cg"] * math.log1p(e.get("ch", 0)) + p["mu"] * e.get("rec", 0))
    if e.get("fz") == 1:
        t -= p["fp"]
    if e.get("stk") == 1:
        t += p.get("stick", 0)
    if e.get("b") is not None:
        t = t + (p["ba"] * (1 - lam) + p["bm"] * lam) * e["b"] + p["bs"] * lam * e.get("bs", 0) + (p["pw"] - p["bm"]) * lam * e.get("bo", 0)
    if p.get("qa") and e.get("q") is not None:
        t += p["qa"] * e["q"]
    return t


def u_feats(g):
    """旧记录没有 r、rec 时按当时的组内顺序补上（近似）。"""
    if all("r" in e for e in g):
        return g, False
    return [dict(e, r=e.get("r", i + 1), rec=e.get("rec", 0)) for i, e in enumerate(g)], True


def u_top(g, p, lam, smax):
    """复现 unified_order 的首位。同分同名次时按 core/logic/lua_sort.h 分区。"""
    keys = [(-u_score(e, p, lam, smax), e["r"]) for e in g]
    best = min(keys)
    if keys.count(best) == 1:
        return g[keys.index(best)]
    # 相等项的先后受其他候选影响，不能单独对并列项做稳定排序。
    # 只求首位，分区后仅需继续处理主元左边的一段。
    order = list(range(len(g)))
    hi = len(g) - 1
    while hi > 0:
        if keys[order[hi]] < keys[order[0]]:
            order[0], order[hi] = order[hi], order[0]
        if hi == 1:
            break
        mid = hi // 2
        if keys[order[mid]] < keys[order[0]]:
            order[mid], order[0] = order[0], order[mid]
        elif keys[order[hi]] < keys[order[mid]]:
            order[hi], order[mid] = order[mid], order[hi]
        if hi == 2:
            break
        order[mid], order[hi - 1] = order[hi - 1], order[mid]
        pivot = keys[order[hi - 1]]
        i, j = 0, hi - 1
        while True:
            i += 1
            while keys[order[i]] < pivot:
                i += 1
            j -= 1
            while pivot < keys[order[j]]:
                j -= 1
            if j < i:
                order[i], order[hi - 1] = order[hi - 1], order[i]
                break
            order[i], order[j] = order[j], order[i]
        hi = i - 1
    return g[order[0]]


def unified_top(rec, p):
    rp = rec["rp"]
    g = rp.get("g")
    if not g:
        return (rec["of"], True) if rp.get("uni") else (None, False)
    g, _ = u_feats(g)
    use_model = any(e.get("s") is not None or e.get("oov") for e in g)
    cc = cand_chars(rp, g)
    lam = u_lam(p, ctx_han(rp), len(rec["input"]), use_model, cc)
    gate = u_gate(p, ctx_han(rp), cc)
    g = u_fill_base(g, p)
    smax = max((e["s"] for e in g if e.get("s") is not None), default=NEG)
    fixed = lam > 0 and g[0].get("oov")
    if lam > 0 and not fixed:
        g = [e for e in g if not e.get("oov")]
    top = g[0] if fixed else u_top(g, p, lam, smax)
    if not fixed and lam > 0 and gate > 0:      # 首位门控，与 rank_unified.gate_top 相同
        base = u_top(g, p, 0.0, smax)
        if top is not base:
            s1, s0 = top.get("s"), base.get("s")
            if s1 is None or s0 is None or s1 - s0 < gate:
                top = base
    w1 = top["t"]
    if rp.get("s2") and lam > 0:
        if "s2cmp" not in rp or w1 != rp.get("s2w1"):
            return None, False
        win = rp["s2cmp"] == 0 or (rp.get("s2n") is not None and rp.get("s2x") is not None
                                    and lam * (rp["s2x"] - rp["s2n"]) > p["alpha"] * math.log(2))
        if win:
            return rp["s2"], True
    # cat == 1 只出现在旧记录里（当时个数不等就把重排结果整体排在最前）；现在的记录是 0 或 2，组外候选留在原位
    if rp.get("cat") == 1 or rp.get("gp1") == 1:
        return w1, True
    return rp.get("n1", rec["of"]), True


def final_top(rec, p, base_w1):
    """返回 (最终首位, 是否已知)。base_w1：当时配置下第一阶段的首位，用来判断第二阶段结果能否沿用。"""
    rp = rec["rp"]
    g = rp.get("g")
    if not g:
        return rec["of"], True          # 没有打分：保持 Rime 原顺序
    order = stage1(g, rec["input"], p)
    w1 = order[0]["t"]
    if rp.get("s2"):
        if p["s2"]:
            if w1 != (rp.get("s2w1") or base_w1):
                return None, False
            return rp["s2"], True
    if rp.get("cat") == 1 or rp.get("gp1") == 1:
        return w1, True
    return rp.get("n1", rec["of"]), True


def base_params(rp):
    c = rp.get("cfg", {})
    return {"fb": c.get("fb", 1.5), "pg": c.get("pg", 1.5), "cg": c.get("cg", 3.0), "fp": c.get("fp", 1.0),
            "gm": c.get("gm", 0), "gms": c.get("gms", 0), "qa": 0, "s2": 1}


CONFIGS = [
    ("当时配置", {}),
    ("只用模型分", {"fb": 0, "pg": 0, "cg": 0, "fp": 0, "gm": 0, "gms": 0, "s2": 0}),
    ("关闭第二阶段", {"s2": 0}),
    ("会话词频 fb=0", {"fb": 0}),
    ("会话词频 fb=0.5", {"fb": 0.5}),
    ("个人词对 pg=0", {"pg": 0}),
    ("纠错记忆 cg=0", {"cg": 0}),
    ("纠错记忆 cg=1", {"cg": 1}),
    ("模糊音扣分 fp=0", {"fp": 0}),
    ("模糊音扣分 fp=2", {"fp": 2}),
    ("模糊音扣分 fp=3", {"fp": 3}),
    ("门控 gm=gms=0", {"gm": 0, "gms": 0}),
    ("门控 gm=gms=0.5", {"gm": 0.5, "gms": 0.5}),
    ("门控 gm=gms=1", {"gm": 1, "gms": 1}),
    ("门控 gm=gms=2", {"gm": 2, "gms": 2}),
    ("Rime quality qa=0.5", {"qa": 0.5}),
    ("Rime quality qa=1", {"qa": 1}),
    ("Rime quality qa=2", {"qa": 2}),
    ("关 AI（Rime 原首位）", {"mode": "off"}),
    ("统一排序", {"mode": "unified"}),
    ("统一排序 λ=0", {"mode": "unified", "lam_max": 0}),
    ("统一排序 alpha=0.5", {"mode": "unified", "alpha": 0.5}),
    ("统一排序 alpha=2", {"mode": "unified", "alpha": 2}),
    ("统一排序 lam_max=0.5", {"mode": "unified", "lam_max": 0.5}),
    ("统一排序 lam_max=2", {"mode": "unified", "lam_max": 2}),
    ("统一排序 lam_ctx_full=2", {"mode": "unified", "lam_ctx_full": 2}),
    ("统一排序 mu=0", {"mode": "unified", "mu": 0}),
    ("统一排序 mu=1.2", {"mode": "unified", "mu": 1.2}),
    ("统一排序 fb=1.5", {"mode": "unified", "fb": 1.5}),
    ("统一排序 top_gate=3", {"mode": "unified", "top_gate": 3}),
    ("统一排序 ime-116 之前的规则", {"mode": "unified", "short_chars": 0, "nc_min_chars": 0}),
]


def evaluate(rec, over, base_w1):
    """按配置返回 (最终首位, 是否已知)。over 为空表示“当时配置”：记录在哪种排序下产生就按哪种重算。"""
    rp = rec["rp"]
    mode = over.get("mode") or ("unified" if rp.get("uni") and not over else "legacy")
    if mode == "off":
        return rec["of"], True
    if mode == "unified":
        p = dict(U_DEFAULTS)
        if not over and rp.get("ucfg"):
            p.update(rp["ucfg"])
            # ime-116 之前的记录没有这两项：当时短候选与长句同一个门槛，上文不足 2 个汉字不用模型
            if "short_gate" not in rp["ucfg"]:
                p["short_chars"] = 0
            if "nc_min_chars" not in rp["ucfg"]:
                p["nc_min_chars"] = 0
            # ime-224 之前的记录没有 qa：当时没有 Rime quality 项
            if "qa" not in rp["ucfg"]:
                p["qa"] = 0
            # 2026-12-23 之前的记录没有 pw：当时个人词频不单独计，有基础分时也按名次加减分
            if "pw" not in rp["ucfg"]:
                p["pw"], p["rank_with_base"] = p["bm"], True
        p.update({k: v for k, v in over.items() if k != "mode"})
        return unified_top(rec, p)
    p = base_params(rp)
    p.update(over)
    return final_top(rec, p, base_w1)


HEAD_EXCLUSIONS = {"pinned": "置顶", "mixed": "混输改首位", "typo": "纠错改首位",
                   "legacy_pin": "旧记录疑似置顶", "legacy_external": "旧记录组外来源未知"}


def head_exclusion(rec):
    """返回不能从打分组还原最终首位的原因，其余记录仍须做一致性检查。"""
    rp = rec["rp"]
    if rp.get("pinned") == 1:
        return "pinned"
    if "post_head" in rec:
        return {1: "mixed", 2: "typo"}.get(rec["post_head"])
    # 旧记录先核对打分窗口与槽位。第二阶段、同文和槽位不明的记录不能仅凭 ft 猜测。
    ft, g, nat = rec.get("ft"), rp.get("g"), rp.get("nat")
    slot = rp.get("gp1")
    if (not ft or not g or not nat or rp.get("s2") or not isinstance(slot, int) or not 1 <= slot <= len(nat)
            or rp.get("n1") != nat[0]["t"] or nat[slot - 1]["t"] != g[0]["t"] or any(e["t"] == ft for e in g)):
        return None
    if "pinned" not in rp and ft == rec.get("of") and ft != rp["n1"]:
        return "legacy_pin"
    # 组内、原生窗口及原首位都没有这个词。符合混输/纠错插入的条件，但旧数据未采集来源。
    inp = rec.get("input", "")
    if (rp.get("uni") and rec.get("of") == rp["n1"] and ft != rp["n1"]
            and rp.get("be") and nat[slot - 1].get("e") == rp["be"] and g[0].get("o") == slot
            and len(inp) >= 3 and all("a" <= ch <= "z" for ch in inp)
            and all(e["t"] != ft for e in nat)):
        return "legacy_external"
    return None


def outside_ranked_head(rec):
    return head_exclusion(rec) is not None


def coverage(recs, rate):
    """所选词在不在打分范围内（回答“答案根本不在候选里”的比例）。"""
    w = defaultdict(float)
    for r in recs:
        rp, wt = r["rp"], corpus_io.weight(r, rate)
        w["total"] += wt
        g = rp.get("g")
        if not g:
            w["未打分（跳过或上文不足）"] += wt
            continue
        hit = next((e for e in g if e["t"] == r["chosen"]), None)
        if hit is not None:
            w["生成的候选（Rime 没给）" if hit.get("inr") == 0 else "在打分组内"] += wt
            continue
        nat = rp.get("nat", [])
        same = [x for x in nat if x.get("e") == rp.get("be")]
        if r["chosen"] in {x["t"] for x in same}:
            w["在同一组，但超出候选数上限"] += wt
        elif r["chosen"] in {x["t"] for x in nat}:
            w["在其他覆盖长度的组（前缀词或整句）"] += wt
        elif rp.get("s2") and r["chosen"] == rp["s2"]:
            w["第二阶段拼出的候选"] += wt
        else:
            w["不在前 20 个候选内"] += wt
    print("\n## 所选词的位置（按抽样率还原）")
    tot = w.pop("total")
    for k, v in sorted(w.items(), key=lambda kv: -kv[1]):
        print(corpus_io.row([k, f"{v:.0f}", f"{100 * v / tot:.1f}%"], (36, 8, 8)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("paths", nargs="+")
    ap.add_argument("--anchor-rate", type=float, default=0.1)
    ap.add_argument("--keep-revised", action="store_true")
    ap.add_argument("--set", action="append", default=[], metavar="名=值")
    ap.add_argument("--uset", action="append", default=[], metavar="名=值")
    ap.add_argument("--check", action="store_true", help="只做自检：当时配置必须复现可比较记录的最终首位，否则退出码 1")
    a = ap.parse_args()

    recs = [r for r in corpus_io.read_replay(a.paths) if r.get("v") == 1 and r.get("rp")]
    _, revised = corpus_io.read_corpus(a.paths)
    n_all = len(recs)
    if not a.keep_revised:
        recs = [r for r in recs if r["id"] not in revised]
    skipped_ew = [r for r in recs if r["rp"].get("cfg", {}).get("ew", 0) > 0]
    recs = [r for r in recs if r not in skipped_ew]
    if not recs:
        sys.exit("没有读到回放记录")

    # 所有配置使用同一批可比较记录，避免置顶词也被算作模型救回或损失。
    n_supported = len(recs)
    excluded = Counter()
    comparable = []
    for r in recs:
        reason = head_exclusion(r)
        if reason:
            excluded[reason] += 1
        else:
            comparable.append(r)
    recs = comparable
    n_outside = n_supported - len(recs)

    # 自检：当时配置必须逐条复现
    base_w1 = {}
    mismatch = 0
    n_uni = n_approx = 0
    for r in recs:
        g = r["rp"].get("g")
        base_w1[r["id"]] = stage1(g, r["input"], base_params(r["rp"]))[0]["t"] if g else None
        top, _ = evaluate(r, {}, base_w1[r["id"]])
        if top != r["ft"]:
            mismatch += 1
        n_uni += bool(r["rp"].get("uni"))
        n_approx += bool(g) and u_feats(g)[1]
    print(f"回放记录 {n_all} 条，去掉 revise {n_all - n_supported - len(skipped_ew)} 条，"
          f"不支持的配置（expected_length_weight>0）{len(skipped_ew)} 条，"
          f"首位不可比较 {n_outside} 条，可比较 {len(recs)} 条，自检不一致 {mismatch} 条")
    if excluded:
        print("不可比较分项  " + "，".join(f"{HEAD_EXCLUSIONS[k]} {n} 条" for k, n in sorted(excluded.items())))
    print(f"其中统一排序下记录的 {n_uni} 条；统一排序按近似特征评估的 {n_approx} 条")
    if a.check:
        sys.exit(1 if mismatch else 0)
    if not recs:
        return

    configs = list(CONFIGS)
    if a.set:
        extra = {}
        for kv in a.set:
            k, _, v = kv.partition("=")
            if k not in PARAMS:
                sys.exit(f"未知参数 {k}，可用：{', '.join(PARAMS)}")
            extra[k] = float(v)
        configs.append(("自定义 " + " ".join(a.set), extra))
    if a.uset:
        extra = {"mode": "unified"}
        for kv in a.uset:
            k, _, v = kv.partition("=")
            if k not in U_DEFAULTS:
                sys.exit(f"未知参数 {k}，可用：{', '.join(U_DEFAULTS)}")
            extra[k] = float(v)
        configs.append(("统一排序自定义 " + " ".join(a.uset), extra))

    print("\n## 首位命中率（按抽样率还原）")
    print("救回、损失：与“当时配置”相比，该配置下变对、变错的次数。")
    widths = (24, 9, 8, 7, 7, 14)
    print(corpus_io.row(["配置", "命中率", "变化", "救回", "损失", "第二阶段未知"], widths))
    base_hit = {}
    for name, over in configs:
        hit_w = tot_w = gain = loss = unknown = 0.0
        for r in recs:
            wt = corpus_io.weight(r, a.anchor_rate)
            top, known = evaluate(r, over, base_w1[r["id"]])
            if not known:
                unknown += wt
                continue
            ok = top == r["chosen"]
            tot_w += wt
            hit_w += wt * ok
            if name == "当时配置":
                base_hit[r["id"]] = ok
            elif base_hit.get(r["id"]) is not None and ok != base_hit[r["id"]]:
                gain += wt * ok
                loss += wt * (not ok)
        rate = 100 * hit_w / tot_w if tot_w else 0
        if name == "当时配置":
            base_rate = rate
        print(corpus_io.row([name, f"{rate:.1f}%", f"{rate - base_rate:+.1f}", f"{gain:.0f}", f"{loss:.0f}",
                             f"{unknown:.0f}"], widths))

    coverage(recs, a.anchor_rate)


if __name__ == "__main__":
    main()
