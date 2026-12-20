#!/usr/bin/env python3
"""候选排序解释工具（离线开发工具，默认不进任何产品路径）。

只做观测：分数、顺序、门控、学习、默认日志都不改。所有数值取自真实业务层（core/logic）当场算出的结果，
本脚本只做编号、对齐、列表和报告，不另写打分公式。

子命令：
  run      合成用例 → 真实业务层（suzu_rank_explain 驱动）→ explain JSON + Markdown，并跑自动断言
  compare  同一批用例在 观察点编译关 / 编译开但接收器空 / 接收器开 三种情况下比较最终候选、顺序与门控
  replay   本机 select_replay.jsonl → 匿名数值特征 → 同一套 C++ unified_* 函数 → 只含序号与数值的报告

用法（在 suzu-ime/ 下）：
  python3 -I tools/rank_explain/rank_explain.py run --bin tmp/rank-explain-on/suzu_rank_explain \
      --cases tools/rank_explain/fixtures/cases.json --out tmp/rank-explain-out --demo
  python3 -I tools/rank_explain/rank_explain.py compare --on tmp/rank-explain-on/suzu_rank_explain \
      --off tmp/rank-explain-off/suzu_rank_explain --cases tools/rank_explain/fixtures/cases.json --out tmp/rank-explain-out
  python3 -I tools/rank_explain/rank_explain.py replay --bin tmp/rank-explain-on/suzu_rank_explain \
      <select_replay.jsonl…> --out tmp/rank-explain-real

隐私：
  - 不加 --demo 时，报告里没有任何候选文字、拼音或上文，只有候选实例编号与数值；
  - --demo 只对 fixtures 里标了 demo=true 的合成用例生效；
  - replay 子命令永远不输出文字，也不输出能还原原文的哈希；文件只写到 --out 指定的本地目录。
  - 不联网；驱动只在 --scratch（默认 tmp/rank-explain-scratch）下写模拟用户目录。

退出状态：0 全部断言通过；1 有断言失败或开关前后不一致；2 用法或驱动错误。
"""
import argparse
import json
import math
import os
import subprocess
import tempfile
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import corpus_io
from replay import HEAD_EXCLUSIONS, head_exclusion, evaluate

def json_safe(value):
    """缺分时总分为负无穷，保持与 C++ 驱动相同的 JSON 字符串表示。"""
    if isinstance(value, float) and not math.isfinite(value):
        return "-inf" if value < 0 else "+inf" if value > 0 else "nan"
    if isinstance(value, dict):
        return {k: json_safe(v) for k, v in value.items()}
    if isinstance(value, list):
        return [json_safe(v) for v in value]
    return value


TOL = 1e-9          # 分项加总与 unified_score 总分的容差（绝对值）；实测见报告 max_abs_diff
TERM_KEYS = ("prior", "beta", "model", "fb", "pg", "cg", "mu", "fuzzy", "stick", "qa")
TERM_NAMES = {
    "prior": "名次先验 −alpha·ln r", "beta": "词典权重 beta·ln(1+dw)", "model": "模型 λ·(s−s_max)",
    "fb": "会话词频 fb·ln(1+fq)", "pg": "个人词对 pg·ln(1+pr)", "cg": "纠错记忆 cg·ln(1+ch)",
    "mu": "最近用过 mu·rec", "fuzzy": "模糊音 −fp", "stick": "沿用上一键 +stick", "qa": "Rime quality qa·q",
}
COEF = {"beta": "beta", "fb": "fb", "pg": "pg", "cg": "cg", "mu": "mu", "fuzzy": "fp", "stick": "stick", "qa": "qa"}
FEAT_OF = {"fb": "fq", "pg": "pr", "cg": "ch", "mu": "rec", "fuzzy": "fz", "stick": "stk", "qa": "q"}
KIND_NAMES = {"n": "Rime 原生", "b": "Rime 原生（模型也生成了）", "g": "模型生成", "l": "词图整句", "s": "前缀拼接"}
SKIP_NAMES = {
    "lt2": "候选不足 2 个，原样输出", "lt2_mixed": "候选不足 2 个，只做了中英混输插入",
    "non_pinyin": "输入不是普通拼音（含数字、大写或符号），原样输出",
    "non_pinyin_mixed": "输入不是普通拼音，只做了中英混输插入",
    "group_lt2": "没有一个覆盖长度有 2 个以上候选（group<2），原样输出",
    "cap_k": "核心返回的候选数少于请求，降低打分组上限后本轮原样输出",
}
DOWNSTREAM = [
    "input-core 的 addons::drop_cold_generated：按冷词删词表与隐藏表删掉 AI 新加的候选（本工具未运行，可能删掉首位的生成词）",
    "input-core 的 ensure()/keep_tail：之后翻页拉到的尾部候选再过长句与字形过滤（只影响打分窗之外）",
    "librime 的菜单高亮同步、各端候选窗渲染、翻页与 ◇ 标记显示",
    "Rime 自身翻译器、userdb 调频与 suzu_native_slot@recent 之前的过滤器（只看到它们交来的顺序）",
]


# ---------------------------------------------------------------- 用例 → 驱动脚本
def norm_cand(c, input_len):
    if isinstance(c, str):
        c = {"text": c}
    return {"text": c["text"], "type": c.get("type", "phrase"), "start": c.get("start", 0),
            "end": c.get("end", input_len), "pinned": bool(c.get("pinned")), "quality": c.get("quality", 0),
            "comment": c.get("comment", "")}


def clean(x):
    s = str(x)
    if "\t" in s or "\n" in s or "\r" in s:
        raise ValueError("字段里不能有 Tab 或换行")
    return s


def to_script(case, readings, explain=True):
    inp = case["input"]
    L = [f"case\t{clean(case['id'])}", f"explain\t{1 if explain else 0}", f"input\t{clean(inp)}",
         f"ai\t{1 if case.get('ai') else 0}"]
    if case.get("ai"):
        L.append("opt\tai_rerank\t1")
    for k, v in (case.get("opts") or {}).items():
        L.append(f"opt\t{clean(k)}\t{1 if v else 0}")
    for k, v in (case.get("cfg") or {}).items():
        L.append(f"cfg\t{clean(k)}\t{clean(v)}")
    for h in case.get("history") or []:
        L.append(f"history\t{clean(h)}")
    for ch, rd in readings.items():
        L.append(f"reverse\t{clean(ch)}\t{clean(rd)}")
    for w, s in (case.get("scores") or {}).items():
        L.append(f"score\t{clean(w)}\t{'NA' if s is None else repr(float(s))}")
    for g in case.get("gen") or []:
        L.append(f"gen\t{clean(g['w'])}\t{repr(float(g['s']))}\t{int(g['r'])}")
    for g in case.get("lattice") or []:
        L.append(f"lattice\t{clean(g['w'])}\t{float(g['s'])!r}")
    if case.get("typo"):
        t = case["typo"]
        m = t.get("margin")
        L.append(f"typo\t{clean(t['w'])}\t{float(t['cost'])!r}\t{'NA' if m is None else repr(float(m))}")
    for q, words in (case.get("tails") or {}).items():
        for w in words:
            L.append(f"tail\t{clean(q)}\t{clean(w)}\t0\t{len(q)}\tphrase")
    cands = [norm_cand(c, len(inp)) for c in case["cands"]]
    # 最近使用提示：与 suzu_native_slot@recent 相同，按置顶等工具之前的 Rime 顺序记提升前名次
    if case.get("hints", True):
        L.append("hint_valid\t1")
        if case.get("hint_input") is not None:
            L.append(f"hint_input\t{clean(case['hint_input'])}")
        rec = set(case.get("recent") or [])
        seen = set()
        for i, c in enumerate(cands):
            if c["text"] in seen:
                continue
            seen.add(c["text"])
            L.append(f"hint\t{clean(c['text'])}\t{i + 1}\t{1 if c['text'] in rec else 0}")
    pairs = case.get("pairs")
    if pairs:
        L.append("pair_init")
        for w in pairs.get("record", []):
            L.append(f"pair_record\t{clean(w)}")
        for ch in pairs.get("choices", []):
            L.append(f"choice\t{clean(ch['prev'])}\t{clean(ch['input'])}\t{clean(ch['word'])}\t{float(ch['w'])}")
    if case.get("stats"):
        L.append("stats\t1")
    for c in cands:
        L.append("cand\t" + "\t".join(clean(x) for x in (c["text"], c["type"], c["start"], c["end"],
                                                          1 if c["pinned"] else 0, c["quality"], c["comment"])))
    L.append("run")
    return "\n".join(L) + "\n"


def run_driver(binary, script, scratch):
    os.makedirs(scratch, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch) as work:
        p = subprocess.run([binary, work], input=script.encode("utf-8"), stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, timeout=120)
    if p.returncode != 0:
        raise RuntimeError(f"驱动退出 {p.returncode}: {p.stderr.decode('utf-8', 'replace')[:500]}")
    return [json.loads(x) for x in p.stdout.decode("utf-8").splitlines() if x.strip()]


# ---------------------------------------------------------------- 解释
def fnum(x):
    if isinstance(x, str):
        return {"+inf": math.inf, "-inf": -math.inf, "nan": math.nan}[x]
    return x


def fl(x):
    return None if x is None else float(fnum(x))


def fmt(x, nd=4):
    if x is None:
        return "—"
    x = fnum(x)
    if isinstance(x, float) and math.isinf(x):
        return "−∞" if x < 0 else "+∞"
    if isinstance(x, bool):
        return "是" if x else "否"
    if isinstance(x, int):
        return str(x)
    return f"{x:.{nd}f}"


class Ids:
    """候选实例编号：原生候选按 Rime 菜单下标 n<下标>；业务层新造的按来源与池内序号；同文字不同来源得到不同编号。"""

    def __init__(self, ex, demo):
        self.demo = demo
        self.text_of = {}
        self.gen_ids = {}
        for i, f in enumerate(ex.get("feats", [])):
            if f["src"] < 0:
                self.gen_ids[f["text"]] = f"{f['kind']}{i}"
        st2 = ex.get("stage2") or {}
        self.s2_text = st2.get("text") or None

    def of(self, item, step=""):
        if item["src"] >= 0:
            iid = f"n{item['src']}"
        elif item["text"] in self.gen_ids:
            iid = self.gen_ids[item["text"]]
        elif self.s2_text and item["text"] == self.s2_text:
            iid = "s2x"
        elif step in ("typo",):
            iid = "typo"
            self.gen_ids[item["text"]] = iid   # 之后各步（final 等）沿用同一编号，首位不算被改
        elif step in ("mixed_lower",):
            iid = "mix"
            self.gen_ids[item["text"]] = iid
        else:
            iid = "x?"
        self.text_of.setdefault(iid, item["text"])
        return iid

    def label(self, iid):
        if self.demo and iid in self.text_of:
            return f"{self.text_of[iid]}({iid})"
        return iid


def feat_id(f, i):
    return f"n{f['src']}" if f["src"] >= 0 else f"{f['kind']}{i}"


def term_state(name, f, p, ex):
    """分项的状态：未启用（系数为 0 或被开关关掉）/ 未执行 / 缺分 / 零值 / 有值 / 未采集。"""
    t = f["terms"]
    if t["weird"]:
        return "未执行（怪词，总分 −∞）"
    if name == "prior":
        return "有值" if t["prior"] != 0 else "零值（r=1）"
    if name == "model":
        if not ex["has_model"]:
            return "未执行（本轮没有模型分：" + (ex.get("s1") or "-") + "）"
        if not t["model_on"]:
            return "未执行（λ=0）"
        if t["model_missing"]:
            return "缺分（λ>0 而模型分无效，总分 −∞）"
        return "有值" if t["model"] != 0 else "零值（组内最高分）"
    if t["model_missing"]:
        return "未执行（总分已是 −∞）"
    if name == "beta":
        return "未启用（beta=0）" if not t["beta_on"] else "有值"
    coef = p[COEF[name]]
    if coef == 0:
        why = ""
        if name == "mu" and ex.get("sw_recent_off"):
            why = "，suzu_recent_off"
        if name == "pg" and ex.get("sw_pairs_off"):
            why = "，suzu_pairs_off"
        if name == "cg" and ex.get("sw_corr_off"):
            why = "，suzu_corr_off"
        return f"未启用（{COEF[name]}=0{why}）"
    if name == "mu" and not (ex["hints_valid"] and ex["hints_input_match"]):
        return "未采集（最近使用提示无效或与本次输入不符，rec 记 0）"
    return "有值" if t[name] != 0 else "零值"


def explain_case(case, out, demo):
    """把驱动的原始记录整理成解释 JSON（与报告同源）。demo=False 时不含任何文字。"""
    ex = out.get("explain")
    if ex is None:
        raise RuntimeError("驱动没有输出 explain（需要 SUZU_RANK_EXPLAIN=1 的构建）")
    show_text = demo and case.get("demo")
    ids = Ids(ex, show_text)
    steps = []
    prev_top = None
    for st in ex["steps"]:
        top = ids.of(st["items"][0], st["name"]) if st["items"] else None
        order = [ids.of(it, st["name"]) for it in st["items"]]
        steps.append({"step": st["name"], "top": top, "top_changed": prev_top is not None and top != prev_top,
                      "order": order})
        prev_top = top
    final_ids = [ids.of(it) for it in out["final"]]
    p = ex["p"]
    res = {"id": case["id"], "demo_text": bool(show_text), "skip": ex["skip"] or None}
    if show_text:
        res["title"] = case.get("title")
        res["input"] = case["input"]
    res["input_len"] = len(case["input"])
    res["np_pinned"] = ex["np"]
    res["mapped"] = len(ex["mapped"])
    res["glyph_dropped"] = ex["glyph_dropped"]

    checks = []
    feats_out = []
    pool_ids = []
    max_diff = 0.0
    if not ex["skip"]:
        lam_rank = {k: r + 1 for r, k in enumerate(ex["order_lam"])}
        base_rank = {k: r + 1 for r, k in enumerate(ex["order_base"])}
        gated_rank = {k: r + 1 for r, k in enumerate(ex["order_gated"])}
        for i, f in enumerate(ex["feats"]):
            fid = feat_id(f, i)
            ids.text_of.setdefault(fid, f["text"])
            pool_ids.append(fid)
            total = fnum(f["total"])
            ssum = sum(f["terms"][k] for k in TERM_KEYS)
            if math.isinf(total):
                diff = 0.0 if (f["terms"]["weird"] or f["terms"]["model_missing"]) else math.inf
            else:
                diff = abs(ssum - total)
            total0 = fnum(f["total0"])
            ssum0 = sum(f["terms0"][k] for k in TERM_KEYS)
            diff0 = 0.0 if math.isinf(total0) and f["terms0"]["weird"] else abs(ssum0 - total0)
            max_diff = max(max_diff, diff, diff0)
            fin = final_ids.index(fid) + 1 if fid in final_ids else None
            terms = {}
            for k in TERM_KEYS:
                stt = term_state(k, f, p, ex)
                v = float(f["terms"][k])
                terms[k] = {"value": v if not stt.startswith(("未", "缺")) else None, "state": stt}
            ff = f["f"]
            feats_out.append({
                "iid": fid, "source": KIND_NAMES.get(f["kind"], f["kind"]) + ("（也在 Rime 菜单里）" if f["kind"] == "g" and f["src"] >= 0 else ""), "kind": f["kind"],
                "span": [f["start"], f["end"]], "menu_pos": f["o"], "pre_recent_rank": f["ro"],
                "pre_recent_state": "有值" if f["ro"] is not None else (
                    "未采集（提示无效或与输入不符）" if not (ex["hints_valid"] and ex["hints_input_match"])
                    else "未采集（提示里没有这个词，按组内位置补）"),
                "group_rank_r": ff["r"], "recent": ff["rec"], "fuzzy": ff["fz"], "stick": ff["stk"],
                "weird": ff["wd"], "fq": ff["fq"], "pr": ff["pr"], "ch": ff["ch"], "dw": ff["dw"],
                "model_score": ff["s"],
                "model_score_state": ("有效" if ff["s"] is not None else ("缺分" if ex["has_model"] else "未执行")),
                "model_rank": f["mr"], "gen_rank": f["gr"], "in_rime": f["inr"],
                "terms": terms, "total": total, "sum_terms": ssum, "abs_diff": diff,
                "total_no_model": total0, "rank_no_model": base_rank.get(i), "rank_model": lam_rank.get(i),
                "rank_after_gate": gated_rank.get(i), "final_pos": fin,
            })
        res["groups"] = [{"end": g["end"], "size": len(g["pos"]), "positions": g["pos"]} for g in ex["groups"]]
        res["best_end"] = ex["best_e"]
        res["pool"] = {"group_size": len(ex["full_pos"]), "kmax": ex["kmax"], "scored_n": ex["n"],
                       "pool_size": len(ex["feats"])}
        res["model"] = {"s1": ex["s1"], "has_model": ex["has_model"],
                        "model_order": [ids.of({"src": -1, "text": w}) if w in ids.gen_ids else
                                        next((feat_id(f, i) for i, f in enumerate(ex["feats"]) if f["text"] == w), "x?")
                                        for w in ex["model_rank"]]}
        zeroed = [k for k in ("mu", "pg", "cg") if ex["cfg_uni"][k] != p[k]]
        res["params"] = {"effective": p, "zeroed_by_switch": zeroed,
                         "lambda": {"value": ex["lam"], "ctx_han": ex["hn"], "cand_chars": ex["cc"],
                                    "input_len": ex["input_len"], "has_model": ex["has_model"],
                                    "ctx_empty": ex["ctx_empty"]}}
        g = ex["gate"]
        res["gate"] = {"evaluated": g["evaluated"], "threshold": g["gate"],
                       "which": ("short_gate" if g["gate"] == p["short_gate"] and ex["hn"] >= 2 and 0 <= ex["cc"] <= p["short_chars"]
                                 else "top_gate"),
                       "reason": g["reason"], "s_new_top": fl(g["s1"]), "s_base_top": fl(g["s0"]), "diff": fl(g["diff"]),
                       "moved": g["moved"]}
        res["base_top"] = feat_id(ex["feats"][ex["base_top"]], ex["base_top"])
        res["order_no_model"] = [feat_id(ex["feats"][k], k) for k in ex["order_base"]]
        res["order_model"] = [feat_id(ex["feats"][k], k) for k in ex["order_lam"]]
        res["order_after_gate"] = [feat_id(ex["feats"][k], k) for k in ex["order_gated"]]
        # 同分：λ 排序里相邻两项总分相等，按原名次 r 决定
        ties = []
        for a, b in zip(ex["order_lam"], ex["order_lam"][1:]):
            ta, tb = fnum(ex["feats"][a]["total"]), fnum(ex["feats"][b]["total"])
            if ta == tb:
                ties.append({"pair": [feat_id(ex["feats"][a], a), feat_id(ex["feats"][b], b)], "total": ta,
                             "rule": "总分相同按 r 升序；r 也相同时按 lua_sort 的固定比较次序"})
        res["ties"] = ties
        s2 = ex["stage2"]
        clauses = {k: s2[k] for k in s2 if k.startswith("c_")}
        res["stage2"] = {"considered": s2["considered"], "entered": s2["entered"], "clauses": clauses,
                         "failed_clauses": [k for k, v in clauses.items() if not v],
                         "have_w2": s2["have_w2"], "cache_hit": s2["cache_hit"], "same_as_rime_top": s2["same_as_o1"],
                         "compared_with_rime_sentence": s2["cmp"], "s_rime": s2["s_n"], "s_spliced": s2["s_x"],
                         "lhs": (ex["lam"] * (s2["s_x"] - s2["s_n"]) if s2["s_n"] is not None and s2["s_x"] is not None else None),
                         "rhs": p["alpha"] * math.log(2), "win": s2["win"], "placement": s2["placement"]}
        # 分池外的候选：只说为什么不在池里，不给分
        absent = []
        body = next(s for s in ex["steps"] if s["name"] == "body")["items"]
        in_pool_src = {f["src"] for f in ex["feats"] if f["src"] >= 0}
        full = set(ex["full_pos"])
        for pos, it in enumerate(body, 1):
            if it["src"] in in_pool_src:
                continue
            if pos not in {q for g in ex["groups"] for q in g["pos"]}:
                why = "不含汉字（emoji/英文），不参与分组"
            elif pos not in full:
                why = f"覆盖到第 {it['end']} 个字母，属于另一组（打分组终点 {ex['best_e']}），留在原位"
            else:
                why = f"在打分组里但超出候选数上限 {ex['kmax']}，没有模型分也不进统一排序，接在打分组之后"
            absent.append({"iid": ids.of(it), "reason": why})
        for it in next(s for s in ex["steps"] if s["name"] == "native")["items"][:ex["np"]]:
            absent.append({"iid": ids.of(it), "reason": "置顶候选（用户显式指定），不参与打分，最后放回最前"})
        for m in ex["mapped"]:
            absent.append({"iid": ids.of(m), "reason": "候选映射（emoji_custom），不参与打分，排完后放回锚点后"})
        res["absent"] = absent
        checks.append({"name": "分项加总 = unified_score 总分", "ok": max_diff <= TOL,
                       "detail": f"max_abs_diff={max_diff:.3e}，容差 {TOL:g}（−∞ 只在怪词或缺分时出现，按状态比对）"})
        checks.append({"name": "观察点重算的顺序 = 生产代码的 sorted 与 base_top", "ok": ex["order_recheck_ok"]})
        checks.append({"name": "unified_score(分项) 与 unified_order(总分) 逐位相等", "ok": ex["total_recheck_ok"]})
        grp = next((s for s in ex["steps"] if s["name"] == "group_ranked"), None)
        if grp:
            gids = [ids.of(it) for it in grp["items"]][:len(ex["order_gated"])]
            checks.append({"name": "门控后的顺序 = 过滤器实际输出的打分组顺序", "ok": gids == res["order_after_gate"],
                           "detail": f"{gids} vs {res['order_after_gate']}"})
        si = out.get("select_info") or {}
        checks.append({"name": "门控判定与选词信息一致（SelectInfo.gated）",
                       "ok": int(bool(g["moved"])) == si.get("gated", 0)})
    res["candidates"] = feats_out
    res["pipeline"] = steps
    res["final_order"] = final_ids
    led = out.get("ledger") or []
    res["ledger"] = [{"iid": final_ids[i] if i < len(final_ids) else "x?", "menu_index": e["menu_index"],
                      "origin": e["origin"]} for i, e in enumerate(led)]
    checks.append({"name": "RerankLedger.resolve 后顺序不变",
                   "ok": [e["text"] for e in led] == [it["text"] for it in out["final"]]})
    res["winner"] = decide_winner(ex, res, steps, final_ids)
    res["downstream_invisible"] = DOWNSTREAM
    res["last_observable"] = "pipeline::RerankLedger::resolve（真实代码，驱动里跑）；之后的步骤见 downstream_invisible"
    res["checks"] = checks
    # 文字表：只有显式合成演示才带
    if show_text:
        res["texts"] = dict(sorted(ids.text_of.items()))
    return res


def decide_winner(ex, res, steps, final_ids):
    """最终首位是哪一步定的：从最后一步往前找最后一次改变首位的步骤。"""
    top = final_ids[0] if final_ids else None
    w = {"top": top}
    if ex["skip"]:
        w.update(rule="skip", why=SKIP_NAMES.get(ex["skip"], ex["skip"]))
        return w
    names = [s["step"] for s in steps]
    changed = [s for s in steps if s["top_changed"]]
    last = changed[-1]["step"] if changed else None
    if last in ("pin_restore",):
        w.update(rule="pinned", why="置顶候选按用户的置顶顺序放回最前，重排结果整体后移")
        return w
    if last == "typo":
        w.update(rule="typo", why="键盘误触纠错把纠错整句插到首位")
        return w
    if last == "mixed_lower":
        w.update(rule="mixed", why="中英混输插入改了首位")
        return w
    if last in ("mapped", "final"):
        w.update(rule="downstream_drop", why=f"{last} 一步改了首位（映射插入或长句/字形删除）")
        return w
    s2 = res.get("stage2") or {}
    if s2.get("placement") == "first":
        w.update(rule="stage2", why=f"第二阶段拼出的整句胜出：λ·(s拼−s原)={fmt(s2['lhs'])} > alpha·ln2={fmt(s2['rhs'])}"
                 if s2.get("compared_with_rime_sentence") else "第二阶段拼出的整句（Rime 首位不是整句，直接置顶）")
        return w
    merged = next((s for s in steps if s["step"] == "merged"), None)
    if merged and merged["order"] and res.get("order_after_gate") and merged["order"][0] != res["order_after_gate"][0]:
        w.update(rule="out_of_group", why="原首位不在打分组（覆盖长度不同），保持原位；打分组的顺序排在它之后")
        return w
    g = res.get("gate") or {}
    if g.get("moved"):
        w.update(rule="gate", why=(f"模型把首位换成 {res['order_model'][0]}，但新首位与无模型基准首位的模型分差 "
                                   f"{fmt(g['diff'])} < 门槛 {fmt(g['threshold'])}（{g['which']}）" if g.get("diff") is not None
                                   else "新首位或基准首位缺模型分，门控按规则恢复基准首位"),
                 restored=res["base_top"])
        return w
    # 统一排序：与组内原首位（r=1）比
    feats = {c["iid"]: c for c in res["candidates"]}
    orig_top = next((c["iid"] for c in res["candidates"] if c["group_rank_r"] == 1), None)
    model_top = res["order_model"][0]
    base_top = res["base_top"]
    if model_top != base_top:
        rule = "unified_model"
        why = (f"有模型时首位从无模型基准 {base_top} 换成 {model_top}，且门控放行"
               f"（分差 {fmt(g.get('diff'))} ≥ 门槛 {fmt(g.get('threshold'))}）")
        rival = base_top
    elif base_top != orig_top:
        rule = "unified_base"
        why = f"统一排序（λ={fmt(res['params']['lambda']['value'])}）把组内原首位 {orig_top} 换成 {base_top}"
        rival = orig_top
    else:
        rule = "rime_kept"
        why = "组内原首位总分仍最高，首位未变"
        rival = res["order_after_gate"][1] if len(res["order_after_gate"]) > 1 else None
    w.update(rule=rule, why=why)
    if rival and top in feats and rival in feats:
        a, b = feats[top], feats[rival]
        delta = {}
        for k in TERM_KEYS:
            va, vb = a["terms"][k]["value"], b["terms"][k]["value"]
            if va is None and vb is None:
                continue
            delta[k] = (va or 0) - (vb or 0)
        ta, tb = a["total"], b["total"]
        margin = (ta - tb) if not (math.isinf(ta) or math.isinf(tb)) else None
        decisive = [k for k, v in sorted(delta.items(), key=lambda kv: -kv[1]) if v > 0]
        w.update(rival=rival, term_delta=delta, margin=margin, decisive_terms=decisive)
        if math.isinf(tb) and tb < 0:
            w["note"] = f"对手 {rival} 总分 −∞（{b['model_score_state']}），不是“分低”"
    return w


# ---------------------------------------------------------------- Markdown
def s1_text(s1):
    if s1 == "off":
        return "off（本轮没调模型）"
    if s1 == "hit":
        return "hit（命中上一键的打分缓存）"
    if s1 == "miss":
        return "miss（缓存未命中，本次实时打分）"
    if s1 and s1.startswith("cap"):
        return s1 + "（核心少返回候选，降组上限）"
    if s1 and s1.startswith("skip:"):
        return s1 + "（打分失败，按无模型处理）"
    return str(s1)


def md_case(r):
    L = []
    title = r.get("title") or ""
    L.append(f"## {r['id']}" + (f" · {title}" if title else ""))
    L.append("")
    if r.get("demo_text"):
        L.append(f"合成演示，显示案例文字。输入 `{r['input']}`。编号 → 文字：" +
                 "，".join(f"{k}={v}" for k, v in r["texts"].items()))
    else:
        L.append(f"匿名模式：只有候选实例编号与数值，输入长度 {r['input_len']}。")
    L.append("")
    w = r["winner"]
    lab = (lambda i: f"{r['texts'][i]}({i})" if r.get("demo_text") and i in r.get("texts", {}) else str(i))
    L.append(f"**最终首位** {lab(w['top'])}，**胜因** `{w['rule']}`：{w['why']}")
    if w.get("decisive_terms") is not None:
        L.append("")
        L.append(f"与 {lab(w['rival'])} 比：总分差 {fmt(w.get('margin'))}；分项差 " +
                 "，".join(f"{k} {w['term_delta'][k]:+.4f}" for k in w["term_delta"]) +
                 (f"；起决定作用（差为正）的项：{', '.join(w['decisive_terms'])}" if w["decisive_terms"] else ""))
        if w.get("note"):
            L.append(f"注意：{w['note']}")
    L.append("")
    if r["skip"]:
        L.append(f"跳过重排：{SKIP_NAMES.get(r['skip'], r['skip'])}。没有打分，也没有分项。")
        L.append("")
    L.append("### 每一步的首位")
    L.append("")
    L.append("| 步骤 | 首位 | 首位变了 | 顺序 |")
    L.append("|---|---|---|---|")
    for s in r["pipeline"]:
        L.append(f"| {s['step']} | {lab(s['top']) if s['top'] else '—'} | {'是' if s['top_changed'] else ''} | "
                 f"{' '.join(lab(x) for x in s['order'])} |")
    L.append(f"| ledger_resolve | {lab(r['ledger'][0]['iid']) if r['ledger'] else '—'} |  | " +
             " ".join(f"{lab(e['iid'])}@{e['menu_index']}" for e in r["ledger"]) + " |")
    L.append("")
    if not r["skip"]:
        lp = r["params"]["lambda"]
        p = r["params"]["effective"]
        L.append("### 有效参数与 λ")
        L.append("")
        L.append(f"alpha={p['alpha']:g} mu={p['mu']:g} fp={p['fp']:g} cg={p['cg']:g} pg={p['pg']:g} fb={p['fb']:g} "
                 f"beta={p['beta']:g} top_gate={p['top_gate']:g} short_gate={p['short_gate']:g}"
                 + (f"；被开关置 0：{', '.join(r['params']['zeroed_by_switch'])}" if r["params"]["zeroed_by_switch"] else ""))
        L.append(f"λ={fmt(lp['value'])}（上文汉字 {lp['ctx_han']}，组首候选 {lp['cand_chars']} 字，输入 {lp['input_len']} 字母，"
                 f"本轮{'有' if lp['has_model'] else '没有'}模型分，打分状态 {s1_text(r['model']['s1'])}）")
        groups_txt = "; ".join("终点%d×%d" % (g["end"], g["size"]) for g in r["groups"])
        L.append(f"分组：{groups_txt}；"
                 f"打分组终点 {r['best_end']}，组内 {r['pool']['group_size']} 个，上限 {r['pool']['kmax']}，"
                 f"打分 {r['pool']['scored_n']} 个，入池（含生成）{r['pool']['pool_size']} 个")
        L.append("")
        L.append("### 打分池（总分降序为有模型的统一排序）")
        L.append("")
        L.append("| 候选 | 来源 | 区间 | 菜单位 | 提升前名次 | r | 最近 | 模糊 | 模型分 | 先验 | 模型项 | 最近项 | 纠错项 | 词对项 | 模糊项 | 总分 | 无模型总分 | 无模型名次 | 有模型名次 | 门控后 | 最终位 |")
        L.append("|" + "---|" * 21)
        order = {k: i for i, k in enumerate(r["order_model"])}
        for c in sorted(r["candidates"], key=lambda c: order.get(c["iid"], 999)):
            t = c["terms"]

            def tv(k):
                v = t[k]
                return fmt(v["value"]) if v["value"] is not None else v["state"].split("（")[0]
            L.append(f"| {lab(c['iid'])} | {c['source']} | [{c['span'][0]},{c['span'][1]}) | {fmt(c['menu_pos'])} | "
                     f"{fmt(c['pre_recent_rank']) if c['pre_recent_rank'] is not None else '未采集'} | {c['group_rank_r']} | "
                     f"{fmt(c['recent'], 0)} | {'是' if c['fuzzy'] else ''} | "
                     f"{fmt(c['model_score']) if c['model_score'] is not None else c['model_score_state']} | "
                     f"{tv('prior')} | {tv('model')} | {tv('mu')} | {tv('cg')} | {tv('pg')} | {tv('fuzzy')} | "
                     f"{fmt(c['total'])} | {fmt(c['total_no_model'])} | {fmt(c['rank_no_model'])} | {fmt(c['rank_model'])} | "
                     f"{fmt(c['rank_after_gate'])} | {fmt(c['final_pos'])} |")
        L.append("")
        states = sorted({f"{k}: {c['terms'][k]['state']}" for c in r["candidates"] for k in TERM_KEYS
                         if c["terms"][k]["value"] is None})
        if states:
            L.append("未计入的分项：" + "；".join(states))
            L.append("")
        g = r["gate"]
        L.append("### 门控、同分、第二阶段")
        L.append("")
        L.append(f"无模型基准首位 {lab(r['base_top'])}，有模型首位 {lab(r['order_model'][0])}；门控 {g['which']}={fmt(g['threshold'])}，"
                 f"判定 `{g['reason']}`，分差 {fmt(g['diff'])}，{'恢复了基准首位' if g['moved'] else '未改动'}。")
        if r["ties"]:
            L.append("同分：" + "；".join(f"{lab(t['pair'][0])} 与 {lab(t['pair'][1])} 总分 {fmt(t['total'])}，{t['rule']}" for t in r["ties"]))
        else:
            L.append("同分：无。")
        s2 = r["stage2"]
        if s2["entered"]:
            L.append(f"第二阶段：已执行，放在 `{s2['placement']}`；与 Rime 整句比分 {fmt(s2['compared_with_rime_sentence'])}，"
                     f"λ·(s拼−s原)={fmt(s2['lhs'])}，alpha·ln2={fmt(s2['rhs'])}。")
        else:
            L.append(f"第二阶段：未执行，不满足的条件 {', '.join(s2['failed_clauses']) or '无'}。")
        L.append("")
        if r["absent"]:
            L.append("### 不在打分池里的候选（不归因于分数）")
            L.append("")
            for a in r["absent"]:
                L.append(f"- {lab(a['iid'])}：{a['reason']}")
            L.append("")
    L.append("### 自动核对")
    L.append("")
    for c in r["checks"]:
        L.append(f"- {'通过' if c['ok'] else '失败'}：{c['name']}" + (f"（{c['detail']}）" if c.get("detail") else ""))
    L.append("")
    L.append("最后可观察边界：" + r["last_observable"] + "。看不到的下游：")
    for d in r["downstream_invisible"]:
        L.append(f"- {d}")
    L.append("")
    return "\n".join(L)


# ---------------------------------------------------------------- 断言
def check_expect(case, r, out):
    fails = []
    exp = case.get("expect") or {}
    texts = [it["text"] for it in out["final"]]
    if "final" in exp and texts[:len(exp["final"])] != exp["final"]:
        fails.append("最终候选顺序不符合预期")
    if "final_top" in exp and (not texts or texts[0] != exp["final_top"]):
        fails.append("首位不符合预期")
    if "winner" in exp and r["winner"]["rule"] != exp["winner"]:
        fails.append(f"winner {r['winner']['rule']} != {exp['winner']}")
    if "gated" in exp and (out.get("select_info") or {}).get("gated", 0) != exp["gated"]:
        fails.append(f"gated {(out.get('select_info') or {}).get('gated')} != {exp['gated']}")
    if "skip" in exp and r["skip"] != exp["skip"]:
        fails.append(f"skip {r['skip']} != {exp['skip']}")
    if "lam" in exp and abs(r["params"]["lambda"]["value"] - exp["lam"]) > 1e-12:
        fails.append(f"lam {r['params']['lambda']['value']} != {exp['lam']}")
    for iid, expected in exp.get("fuzzy_terms", {}).items():
        actual = next((c["terms"]["fuzzy"]["value"] for c in r["candidates"] if c["iid"] == iid), None)
        if actual != expected:
            fails.append(f"{iid} fuzzy {actual} != {expected}")
    for c in r["checks"]:
        if not c["ok"]:
            fails.append("check: " + c["name"] + " " + c.get("detail", ""))
    # 不变量：池外候选不能有分数
    pool = {c["iid"] for c in r["candidates"]}
    for a in r.get("absent", []):
        if a["iid"] in pool:
            fails.append(f"absent {a['iid']} 也在池里")
    return fails


def cmd_run(a):
    data = json.load(open(a.cases, encoding="utf-8"))
    os.makedirs(a.out, exist_ok=True)
    allres, md, nfail = [], ["# 候选排序解释 · 合成用例", "",
                             "数值取自真实业务层（suzu_rank_explain 驱动 + SUZU_RANK_EXPLAIN 观察点）。", ""], 0
    summary = []
    for case in data["cases"]:
        if a.only and case["id"] not in a.only:
            continue
        outs = run_driver(a.bin, to_script(case, data["readings"]), a.scratch)
        out = outs[0]
        r = explain_case(case, out, a.demo)
        fails = check_expect(case, r, out)
        r["assert_failures"] = fails
        nfail += bool(fails)
        allres.append(r)
        md.append(md_case(r))
        summary.append((case["id"], r["winner"]["rule"], "通过" if not fails else "失败：" + "；".join(fails)))
    if not allres:
        raise ValueError("没有匹配的用例")
    with open(os.path.join(a.out, "explain.json"), "w", encoding="utf-8") as f:
        json.dump(json_safe(allres), f, allow_nan=False, ensure_ascii=False, indent=1)
    md.insert(4, "| 用例 | 胜因 | 断言 |\n|---|---|---|\n" + "\n".join(f"| {i} | {w} | {s} |" for i, w, s in summary) + "\n")
    with open(os.path.join(a.out, "explain.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(md))
    for i, w, s in summary:
        print(f"{i:16s} {w:14s} {s}")
    print(f"用例 {len(summary)} 个，断言失败 {nfail} 个；输出 {a.out}/explain.json、explain.md")
    return 1 if nfail else 0


# ---------------------------------------------------------------- 开关前后对照
def final_sig(out):
    si = out.get("select_info") or {}
    return {"final": [(it["text"], it["type"], it["comment"], it["start"], it["end"], it["src"], it["pinned"], it["shadow"])
                      for it in out["final"]],
            "ledger": [(e["text"], e["menu_index"], e["origin"]) for e in out.get("ledger", [])],
            "gated": si.get("gated"), "bt": si.get("bt"), "ft": si.get("ft"), "mtop": si.get("mtop"),
            "s1": si.get("s1"), "s2": si.get("s2"), "rp": si.get("rp")}


def cmd_compare(a):
    data = json.load(open(a.cases, encoding="utf-8"))
    os.makedirs(a.out, exist_ok=True)
    rows, diffs = [], 0
    n_cand = 0
    for case in data["cases"]:
        c2 = dict(case, stats=True)   # 同时比较回放字段 rp
        off = run_driver(a.off, to_script(c2, data["readings"], explain=False), a.scratch)[0]
        on0 = run_driver(a.on, to_script(c2, data["readings"], explain=False), a.scratch)[0]
        on1 = run_driver(a.on, to_script(c2, data["readings"], explain=True), a.scratch)[0]
        s_off, s_on0, s_on1 = final_sig(off), final_sig(on0), final_sig(on1)
        keys = [k for k in s_off if not (s_off[k] == s_on0[k] == s_on1[k])]
        diffs += bool(keys)
        n_cand += len(s_off["final"])
        rows.append({"id": case["id"], "candidates": len(s_off["final"]), "gated": s_off["gated"],
                     "identical": not keys, "differing_fields": keys})
    rep = {"cases": len(rows), "candidates_compared": n_cand, "cases_with_diff": diffs, "rows": rows,
           "fields": "final(text,type,comment,start,end,src,pinned,shadow)、ledger(text,menu_index,origin)、"
                     "select_info(gated,bt,ft,mtop,s1,s2,rp)",
           "builds": {"off": a.off, "on": a.on}}
    with open(os.path.join(a.out, "compare.json"), "w", encoding="utf-8") as f:
        json.dump(rep, f, ensure_ascii=False, indent=1)
    print(f"开关对照：用例 {len(rows)} 个，候选 {n_cand} 个，三种构建/开关下有差异的用例 {diffs} 个")
    return 1 if diffs else 0


# ---------------------------------------------------------------- 回放记录（真实或合成）→ 匿名解释
RP_FIELDS = {
    "g[].r": "组内原名次（提升前）", "g[].s": "模型分", "g[].fq/pr/ch": "会话词频/词对/纠错记忆", "g[].rec": "最近用过",
    "g[].fz": "模糊音", "g[].wd": "怪词", "g[].stk": "沿用上一键", "g[].dw": "词典权重", "g[].mr": "模型名次",
    "g[].o": "候选窗位次", "g[].gen/gr/inr/spl": "生成与拼接来源", "ucfg": "有效统一排序参数（已含开关置 0）",
    "lam": "当时的 λ", "hn": "上文汉字数", "cc": "组首候选字数", "s2/s2w1/s2win/s2n/s2x/s2cmp": "第二阶段",
    "pinned": "最终首位是否为置顶候选（存在置顶或映射时记录）",
    "post_head（顶层）": "打分回填后改首位的来源（0 无，1 混输，2 纠错），置顶另计",
    "gp1/be/cat": "打分组位置与合并方式",
}
NOT_IN_RP = [
    "各分项数值与总分（可由同一 C++ 函数从特征重算，本工具就是这样做的）",
    "门控阈值的选择与差值（可由 ucfg+hn+cc 经同一 C++ 函数重算）",
    "置顶候选数与候选映射（rp 不记 np、mapped）",
    "候选的覆盖区间 start/end（g 里没有，nat 只有终点 e）",
    "rank_hints 是否有效、提示里的原始名次 ro（rp 只记换算后的 r）",
    "第二阶段未执行时是哪一个条件不满足（rp 只在执行后记）",
    "打分组之后的混输插入、纠错插入、长句与字形删除、置顶放回的完整顺序",
    "下游 drop_cold_generated 是否删了候选",
    "s1 结果码（在选词记录顶层，不在 rp 里）、模型是否超时",
]


def anon_replay_case(rid, rec):
    """回放记录 → 驱动的 rcase 脚本：只放数值，不放文字。返回 (script, meta)；meta 里只有序号与数值。"""
    rp = rec["rp"]
    g = rp.get("g") or []
    unknown = []
    L = [f"rcase\t{rid}"]
    ucfg = rp.get("ucfg")
    if not ucfg:
        unknown.append("ucfg（按当前默认值）")
        ucfg = {}
    for k, v in ucfg.items():
        if not k.isascii() or not k.replace("_", "").isalnum():
            raise ValueError("无效参数名")
        L.append(f"rparam\t{clean(k)}\t{float(v)!r}")
    for k in ("short_gate", "nc_min_chars"):
        if ucfg and k not in ucfg:
            L.append(f"rparam\t{'short_chars' if k == 'short_gate' else k}\t0.0")
            unknown.append(f"ucfg.{k}（旧版记录，按 0）")
    if ucfg and "qa" not in ucfg:  # ime-224 之前的记录：当时没有 Rime quality 项
        L.append("rparam\tqa\t0.0")
    hn = rp.get("hn")
    if not isinstance(hn, int):
        unknown.append("hn（未采集，按 0：λ 只能从 lam 字段核对）")
        hn = 0
    cc = rp.get("cc")
    if not isinstance(cc, int):
        unknown.append("cc（未采集，按 -1）")
        cc = -1
    use_model = any(e.get("s") is not None for e in g)
    L.append(f"rctx\t{hn}\t{cc}\t{len(rec.get('input', ''))}\t{1 if use_model else 0}")
    missing_r = any("r" not in e for e in g)
    missing_rec = any("rec" not in e for e in g)
    if missing_r:
        unknown.append("g[].r（未采集，按组内顺序补）")
    if missing_rec:
        unknown.append("g[].rec（未采集，按 0 补；不是零值）")
    for i, e in enumerate(g):
        def nv(k, d=0):
            v = e.get(k, d)
            return "NA" if v is None else repr(float(v))
        L.append("rfeat\t" + "\t".join([str(int(e.get("r", i + 1))), nv("s", None), nv("fq"), nv("pr"), nv("ch"),
                                         nv("rec"), str(int(e.get("fz", 0) or 0)), str(int(e.get("wd", 0) or 0)),
                                         str(int(e.get("stk", 0) or 0)), nv("dw", None), nv("q", None)]))
    L.append("rrun")
    # 记录里的结果只换成序号：最终首位、所选词在 g 里的下标（文字不出这个函数）
    texts = [e.get("t") for e in g]
    meta = {"rid": rid, "n": len(g), "unknown": unknown, "lam_recorded": rp.get("lam"),
            "gated_recorded": rec.get("gated"),
            "ft_indices": [i for i, t in enumerate(texts) if t == rec.get("ft")],
            "original_matches": rec.get("ft") == rp["n1"] if rp.get("n1") else None,
            "chosen_idx": texts.index(rec["chosen"]) if rec.get("chosen") in texts else None,
            "outside": head_exclusion(rec), "s2_present": bool(rp.get("s2")),
            "gp1": 1 if rp.get("cat") == 1 else rp.get("gp1"), "kind": rec.get("kind"),
            "kinds": ["生成" if e.get("inr") == 0 else ("拼接" if e.get("spl") else "原生") for e in g]}
    return "\n".join(L) + "\n", meta


def replay_explain(out, meta):
    res = {"rid": meta["rid"], "n": meta["n"], "unknown_fields": meta["unknown"], "kind": meta["kind"],
           "lam": out["lam"], "lam_recorded": meta["lam_recorded"],
           "lam_matches_record": meta["lam_recorded"] is None or abs(out["lam"] - meta["lam_recorded"]) < 1e-6,
           "gate": out["gate"], "gate_value": out["gate_value"], "gated": out["gated"],
           "gated_recorded": meta["gated_recorded"],
           "order_no_model": [f"c{k}" for k in out["order_base"]], "order_model": [f"c{k}" for k in out["order_lam"]],
           "order_after_gate": [f"c{k}" for k in out["order_gated"]], "total_recheck_ok": out["total_recheck_ok"]}
    cands = []
    mx = 0.0
    for i, f in enumerate(out["feats"]):
        tot = fnum(f["total"])
        s = sum(f["terms"][k] for k in TERM_KEYS)
        d = 0.0 if math.isinf(tot) else abs(s - tot)
        mx = max(mx, d)
        cands.append({"iid": f"c{i}", "source": meta["kinds"][i], "r": f["f"]["r"], "terms": f["terms"],
                      "total": tot, "total_no_model": fnum(f["total0"])})
    res["candidates"] = cands
    res["max_abs_diff"] = mx
    top = out["order_gated"][0] if out["order_gated"] else None
    if meta["outside"]:
        res["final_top_check"] = f"不可比较（{HEAD_EXCLUSIONS[meta['outside']]}）"
    elif meta["s2_present"]:
        res["final_top_check"] = "unknown（有第二阶段，最终首位取决于第二阶段比分）"
    elif meta["gp1"] == 1:
        res["final_top_check"] = "一致" if top in meta["ft_indices"] else "不一致（打分组首位不同）"
    elif meta["gp1"] and meta["original_matches"] is not None:
        # 回填只改打分组覆盖的槽位，未触及首槽时保留 n1。
        res["final_top_check"] = "一致" if meta["original_matches"] else "不一致（原首槽未保留）"
    else:
        res["final_top_check"] = "unknown（缺少槽位或原首位）"
    res["chosen"] = f"c{meta['chosen_idx']}" if meta["chosen_idx"] is not None else "不在打分组"
    return res


def cmd_replay(a):
    # 大文件按批处理，默认只保留汇总。只有显式指定 --details 时才保留匿名逐条解释。
    from collections import Counter
    from itertools import islice

    revised = corpus_io.read_corpus(a.corpus)[1] if a.corpus else set()

    def records():
        for path in a.paths:
            for line in corpus_io.lines(path):
                try:
                    r = json.loads(line)
                except json.JSONDecodeError:
                    continue  # 活动文件的最后一行可能尚未写完
                rp = r.get("rp") or {}
                if (r.get("v") == 1 and rp.get("uni") and rp.get("g")
                        and not rp.get("cfg", {}).get("ew") and r.get("id") not in revised):
                    yield r

    rows = records()
    if a.limit:
        rows = islice(rows, a.limit)
    final = Counter()
    excluded = Counter()
    py_diff = Counter()
    details = []
    count = gate_diff = lam_diff = score_diff = 0
    max_diff = 0.0
    while batch := list(islice(rows, 100)):
        scripts, metas = zip(*(anon_replay_case(f"r{count+i}", r) for i, r in enumerate(batch)))
        outs = run_driver(a.bin, "".join(scripts), a.scratch)
        if len(outs) != len(batch) or any(not o["explain_build"] for o in outs):
            raise RuntimeError("回放输出不完整或观察点未编译")
        for r, o, m in zip(batch, outs, metas):
            x = replay_explain(o, m)
            count += 1
            state = x["final_top_check"].split("（")[0]
            final[state] += 1
            lam_diff += not x["lam_matches_record"]
            gate_diff += x["gated_recorded"] is not None and int(x["gated"]) != x["gated_recorded"]
            max_diff = max(max_diff, x["max_abs_diff"])
            score_diff += not x["total_recheck_ok"] or x["max_abs_diff"] > TOL
            if m["outside"]:
                excluded[HEAD_EXCLUSIONS[m["outside"]]] += 1
            else:
                py_top, known = evaluate(r, {}, None)
                if known and py_top != r.get("ft"):
                    if not m["ft_indices"] and not m["s2_present"]:
                        py_diff["组外首位"] += 1
                    elif state == "一致":
                        py_diff["C++ 一致但 Python 不一致"] += 1
                    else:
                        py_diff["其他"] += 1
            if a.details:
                details.append(x)
    if not count:
        raise ValueError("没有可回放的统一排序记录")
    agg = {"records": count, "final_top": dict(final), "excluded_heads": dict(excluded),
           "replay_py_mismatch": dict(py_diff),
           "lam_mismatch": lam_diff, "gated_mismatch": gate_diff, "score_mismatch": score_diff,
           "max_abs_diff": max_diff}
    print(json.dumps(agg, ensure_ascii=False))
    os.makedirs(a.out, exist_ok=True)
    agg.update(rp_fields=RP_FIELDS, not_in_rp=NOT_IN_RP)
    with open(os.path.join(a.out, "replay_explain.json"), "w", encoding="utf-8") as f:
        json.dump(json_safe({"summary": agg, "records": details}), f, allow_nan=False, ensure_ascii=False, indent=1)
    return int(bool(final["不一致"] or lam_diff or gate_diff or score_diff or py_diff))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--bin", required=True)
    r.add_argument("--cases", required=True)
    r.add_argument("--out", required=True)
    r.add_argument("--demo", action="store_true", help="合成演示：demo=true 的用例显示文字")
    r.add_argument("--only", nargs="*")
    r.add_argument("--scratch", default="tmp/rank-explain-scratch")
    c = sub.add_parser("compare")
    c.add_argument("--on", required=True)
    c.add_argument("--off", required=True)
    c.add_argument("--cases", required=True)
    c.add_argument("--out", required=True)
    c.add_argument("--scratch", default="tmp/rank-explain-scratch")
    p = sub.add_parser("replay")
    p.add_argument("--bin", required=True)
    p.add_argument("paths", nargs="+")
    p.add_argument("--out", required=True)
    p.add_argument("--limit", type=int, default=0)
    p.add_argument("--corpus", action="append", help="用指定选词语料或目录排除已撤回记录")
    p.add_argument("--details", action="store_true", help="同时输出匿名逐条解释，默认只输出汇总")
    p.add_argument("--scratch", default="tmp/rank-explain-scratch")
    a = ap.parse_args()
    try:
        return {"run": cmd_run, "compare": cmd_compare, "replay": cmd_replay}[a.cmd](a)
    except (RuntimeError, OSError, ValueError, KeyError, TypeError) as e:
        if a.cmd == "replay":
            print("回放失败，请检查输入格式、驱动构建和输出目录", file=sys.stderr)
            return 2
        print(f"错误：{e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
