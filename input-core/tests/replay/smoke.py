#!/usr/bin/env python3
"""冒烟回放：约 20 题，加一段选词、翻页、退格、上屏操作和一段方案工具输入，用 suzu_replay --fast 跑，一分钟内出结果。

用途是功能对照，不测延迟。改代码前后各跑一次，用 --compare 比较两份轨迹，只看候选、注释、组合、上屏、
高亮与页码，忽略耗时。

确定性（2026-12-07 实测，M1 Pro）：
  - --no-ai：只有 Rime 与工具链，和别的重负载同时跑也逐条一致。严格对照用这一档。
  - 开 AI：快速模式下模型请求都等到算完，不再受超时影响；串行跑基本逐条一致（6 次里有 1 次出现 1 条首选不同）。
    和别的重负载同时跑时，模型的数值会有微小漂移，分数接近的候选会换位，偶尔首选也会变。所以开 AI 的一档
    不要和别的重任务同时跑；“只有第 2 名以后不同”不算失败；个别首选不同先重跑一次，重跑还在才算问题。

部署缓存：用户目录里编好的 build/ 按词库文件（*.dict.yaml、cn_dicts、en_dicts 等）的路径、大小与修改时间缓存。
只改方案 yaml 时复用缓存，Rime 只增量重编方案，不重编词典。缓存在 --work/deploy-cache/ 下。

不读写 ~/Library/Rime 与已安装 Suzu 的用户目录；模型以软链接接入隔离的用户目录，只读。

用法（suzu-ime 根目录）：
  python3 input-core/tests/replay/smoke.py --replay tmp/build-input-core/suzu_replay \\
      --shared <SharedSupport 目录> --work tmp/smoke --out tmp/smoke/after.jsonl [--compare tmp/smoke/before.jsonl]
  加 --no-ai 不加载模型（只看 Rime 与工具链）。
"""
import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
DICT_PARTS = ("cn_dicts", "cn_dicts_cell", "en_dicts", "opencc")
COMPARE_KEYS = ("event", "commit", "preedit", "highlighted", "page_no", "cands")


def word2py(shared: Path) -> dict:
    m = {}
    for name in ("base", "ext", "8105"):
        p = shared / "cn_dicts" / f"{name}.dict.yaml"
        if not p.exists():
            continue
        body = False
        for line in p.read_text(encoding="utf-8", errors="ignore").splitlines():
            if not body:
                body = line.strip() == "..."
                continue
            parts = line.split("\t")
            if len(parts) < 2 or not parts[0] or line.startswith("#"):
                continue
            py = parts[1].replace(" ", "")
            if py.isascii() and py.isalpha() and parts[0] not in m:
                m[parts[0]] = py
    return m


def greedy_py(text: str, w2p: dict, max_chars: int = 10) -> str:
    han = "".join(ch for ch in text if "一" <= ch <= "鿿")[:max_chars]
    out, i = [], 0
    while i < len(han):
        for n in range(min(4, len(han) - i), 0, -1):
            py = w2p.get(han[i:i + n])
            if py:
                out.append(py)
                i += n
                break
        else:
            return ""
    return "".join(out)


def write_script(path: Path, shared: Path, ai: bool, n_short: int = 14, n_long: int = 6) -> int:
    """固定题目：cases.tsv 里按顺序取前 n_short 道短词题和 n_long 道长句题，再加一段操作和一段方案工具。"""
    w2p = word2py(shared)
    out = [f"option ai_rerank {1 if ai else 0}"]
    if ai:
        out += ["ctx 今天天气不错", "keys nihao", "wait_ai 15000", "clear"]
    short = long_ = 0
    for line in (REPO / "tests" / "parity" / "data" / "cases.tsv").read_text(encoding="utf-8").splitlines():
        parts = line.split("\t")
        if len(parts) < 4 or not parts[2].strip():
            continue
        ctx = parts[2].strip()
        if short < n_short:
            py = w2p.get(parts[3].split("|")[0])
            if py and len(py) >= 2:
                out += [f"ctx {ctx}", f"keys {py}", "settle", "clear"]
                short += 1
                continue
        if long_ < n_long and len(ctx) >= 6:
            py = greedy_py(ctx, w2p)
            if len(py) >= 12:
                out += ["ctx 今天", f"keys {py}", "settle", "clear"]
                long_ += 1
        if short >= n_short and long_ >= n_long:
            break
    # 操作：翻页、选词（含部分上屏）、退格、高亮、整句上屏、空格上屏
    out += [
        "ctx 我们明天",
        "keys qushanghai",
        "page_down", "page_up",
        "select 1",
        "keys {backspace}",
        "clear",
        "ctx ",
        "keys nihaoshijie",
        "highlight 2",
        "select 0",
        "select 0",
        "clear",
        "keys woaibeijing{space}",
        "keys shurufa{enter}",
        "clear",
    ]
    # 方案工具：每段输入都能触发一个工具（长词优先、计算器、Unicode、数字大写、农历、英文与自动大写、
    # 降低英文、v 模式、辅码、以词定字）。日期、时间、UUID 每次输出不同，不放进来。
    for keys in ("xian", "tian", "jiean", "cC1+2*3", "U62fc", "R1234.5", "N20261207", "hello", "Hello",
                 "can", "v", "ni`r", "shui`s"):
        out += [f"keys {keys}", "settle", "clear"]
    out += ["keys beijing[", "clear", "keys beijing]", "clear"]
    # 键盘选词：数字键、空格、- = 翻页、上下键移动高亮，以及部分选词后接着打字
    out += [
        "keys nihao2", "clear",
        "keys shijie=1", "clear",
        "keys zhongguo{down}{down}{space}", "clear",
        "keys women-{pgdn}{pgdn}{pgup}3", "clear",
        "keys xianzai{up}{down}{down}{up}2", "clear",
        "keys wojintianqushanghaikaihui1", "keys 1", "keys {space}", "clear",
        "keys ceshi=={pgup}{down}{space}", "clear",
    ]
    path.write_text("\n".join(out) + "\n", encoding="utf-8")
    return short + long_


def dict_fingerprint(shared: Path) -> str:
    h = hashlib.sha1()
    files = []
    for p in sorted(shared.iterdir()):
        if p.name in DICT_PARTS and p.is_dir():
            files += sorted(q for q in p.rglob("*") if q.is_file())
        elif p.name.endswith(".dict.yaml") or p.name.endswith("_pack.yaml"):
            files.append(p)
    for f in files:
        st = f.stat()
        h.update(f"{f.relative_to(shared)}\t{st.st_size}\t{st.st_mtime_ns}\n".encode())
    return h.hexdigest()[:16]


def link_model(user: Path, model: Path) -> None:
    for f in (model, model.with_name("suzu.vocab.txt")):
        dst = user / f.name
        if f.exists() and not dst.exists():
            dst.symlink_to(f)


def run(replay: Path, shared: Path, user: Path, script: Path, trace: Path, fast=True, deploy=False) -> dict:
    cmd = [str(replay), "--shared", str(shared), "--user", str(user), "--schema", "rime_ice",
           "--script", str(script), "--trace", str(trace)]
    if fast:
        cmd.append("--fast")
    if deploy:
        cmd.append("--full-deploy")
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        raise SystemExit(f"suzu_replay 失败：{p.stderr[-2000:]}")
    return json.loads([ln for ln in p.stdout.splitlines() if ln.startswith("{")][-1])


def prepare_user(args, user: Path) -> str:
    """从部署缓存复制用户目录；没有缓存就新建、部署一次并存进缓存。返回缓存状态。"""
    cache = args.work / "deploy-cache" / dict_fingerprint(args.shared)
    if user.exists():
        shutil.rmtree(user)
    if cache.exists():
        shutil.copytree(cache, user, symlinks=True)
        state = "hit"
    else:
        user.mkdir(parents=True)
        warm = args.work / "deploy.txt"
        warm.write_text("option ai_rerank 0\nkeys ni\nclear\n", encoding="utf-8")
        run(args.replay, args.shared, user, warm, args.work / "deploy.jsonl", deploy=True)
        tmp = cache.with_suffix(".tmp")
        if tmp.exists():
            shutil.rmtree(tmp)
        shutil.copytree(user, tmp, symlinks=True)
        tmp.rename(cache)
        state = "miss"
    if args.model and not args.no_ai:
        link_model(user, args.model)
    return state


def norm(row: dict) -> dict:
    r = {k: row.get(k) for k in COMPARE_KEYS}
    r["cands"] = [(c.get("text"), c.get("comment")) for c in row.get("cands", [])]
    return r


def compare(a: Path, b: Path, limit: int = 10) -> int:
    """逐条比较两份轨迹。返回首选、上屏、组合、高亮或页码不同的条数；只有第 2 名以后不同的另计，不算失败。"""
    ra = [norm(json.loads(x)) for x in a.read_text(encoding="utf-8").splitlines() if x.strip()]
    rb = [norm(json.loads(x)) for x in b.read_text(encoding="utf-8").splitlines() if x.strip()]
    major = minor = 0
    if len(ra) != len(rb):
        print(f"快照数不同：{a.name} {len(ra)}，{b.name} {len(rb)}")
        major += 1
    for i, (x, y) in enumerate(zip(ra, rb)):
        if x == y:
            continue
        head_same = all(x[k] == y[k] for k in COMPARE_KEYS if k != "cands") and x["cands"][:1] == y["cands"][:1]
        if head_same:
            minor += 1
        else:
            major += 1
        if major + minor <= limit:
            print(f"第 {i + 1} 条（{x['event']}）{'第 2 名以后' if head_same else '首选或状态'}不同：")
            for k in COMPARE_KEYS:
                if x[k] != y[k]:
                    print(f"  {k}: {x[k]!r}\n  {' ' * len(k)}  {y[k]!r}")
    print(f"对照：{len(ra)} 条快照；首选或状态不同 {major} 条，只有第 2 名以后不同 {minor} 条")
    return major


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--replay", type=Path, required=True)
    ap.add_argument("--shared", type=Path, required=True)
    ap.add_argument("--work", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--compare", type=Path)
    ap.add_argument("--model", type=Path,
                    default=Path.home() / "Library" / "Application Support" / "Suzu" / "suzu.gguf")
    ap.add_argument("--no-ai", action="store_true")
    a = ap.parse_args()
    a.work = a.work.resolve()
    a.work.mkdir(parents=True, exist_ok=True)
    a.shared = a.shared.resolve()

    t0 = time.monotonic()
    user = a.work / "user"
    state = prepare_user(a, user)
    t1 = time.monotonic()
    script = a.work / ("script-noai.txt" if a.no_ai else "script.txt")
    n = write_script(script, a.shared, not a.no_ai)
    res = run(a.replay, a.shared, user, script, a.out)
    t2 = time.monotonic()
    print(f"部署缓存 {state}（{t1 - t0:.1f} s），回放 {n} 题 {res['keys']} 键（{t2 - t1:.1f} s），轨迹 {a.out}")
    if a.compare:
        return 1 if compare(a.compare, a.out) else 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
