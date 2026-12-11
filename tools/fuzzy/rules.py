"""模糊音研究共用的规则表与小工具（只做离线评测，不进产品）。

- PAIRS：按“音对”拆开的模糊音规则（每对双向），对应设计里“用户按音对独立开关”的粒度。
- VARIANTS：stage_rime.py 生成的 Rime 方案变体。
- perturb()：按某个音对把正确拼音改成用户可能打出的模糊拼音（合成扰动数据）。
- fuzzy_raw()：core/logic/rerank_filter.cpp 里同名函数的 Python 版（判断候选是不是靠模糊音或纠错凑出来的）。
"""
import re

# 音对 → (派生规则列表, 扰动方向列表)。派生规则写成 Rime 拼写运算（derive/fuzz 的模式与替换），扰动用 Python 正则。
# 每对的规则都取自 rime_ice.schema.yaml 里注释掉的官方模糊音规则，按对拆开。
PAIRS = {
    "z-zh": (["^zh/z", "^z([^h])/zh$1"], [(r"^zh", "z"), (r"^z(?!h)", "zh")]),
    "c-ch": (["^ch/c", "^c([^h])/ch$1"], [(r"^ch", "c"), (r"^c(?!h)", "ch")]),
    "s-sh": (["^sh/s", "^s([^h])/sh$1"], [(r"^sh", "s"), (r"^s(?!h)", "sh")]),
    "an-ang": (["ang$/an", "an$/ang"], [(r"ang$", "an"), (r"an$", "ang")]),
    "en-eng": (["eng$/en", "en$/eng"], [(r"eng$", "en"), (r"en$", "eng")]),
    "in-ing": (["ing$/in", "in$/ing"], [(r"ing$", "in"), (r"in$", "ing")]),
    "n-l": (["^n/l", "^l/n"], [(r"^n", "l"), (r"^l", "n")]),
    "f-h": (["^f/h", "^h/f"], [(r"^f", "h"), (r"^h", "f")]),
    "r-l": (["^r/l", "^l/r"], [(r"^r", "l"), (r"^l", "r")]),
    "ian-iang": (["iang$/ian", "ian$/iang"], [(r"iang$", "ian"), (r"ian$", "iang")]),
    "uan-uang": (["uang$/uan", "uan$/uang"], [(r"uang$", "uan"), (r"uan$", "uang")]),
}

# 产品现在开着的 6 对（rime-suzu tools/gen_typo_rules.py 的 FUZZY，规则写法略不同但效果相同）
PROD_PAIRS = ["z-zh", "c-ch", "s-sh", "an-ang", "en-eng", "in-ing"]
EXT_PAIRS = PROD_PAIRS + ["n-l", "f-h", "r-l", "ian-iang", "uan-uang"]

PROD_FUZZY_RULES = [   # algebra_extra.yaml 开头的 8 条，原样
    "derive/^([zcs])h/$1/",
    "derive/^([zcs])([^h])/$1h$2/",
    "derive/ang$/an/",
    "derive/an$/ang/",
    "derive/eng$/en/",
    "derive/en$/eng/",
    "derive/ing$/in/",
    "derive/in$/ing/",
]


def pair_rules(pairs, op):
    out = []
    for p in pairs:
        for r in PAIRS[p][0]:
            out.append("%s/%s/" % (op, r))
    return out


VARIANTS = {
    "base": lambda extra_file: [],
    "prod": lambda extra_file: load_extra(extra_file),
    "d6": lambda extra_file: list(PROD_FUZZY_RULES),
    "z6": lambda extra_file: [r.replace("derive/", "fuzz/", 1) for r in PROD_FUZZY_RULES],
    "dext": lambda extra_file: pair_rules(EXT_PAIRS, "derive"),
    "zext": lambda extra_file: pair_rules(EXT_PAIRS, "fuzz"),
}


def load_extra(path):
    rules = []
    for ln in open(path, encoding="utf-8"):
        m = re.match(r"^\s+-\s+(\S.*)$", ln)
        if m:
            rules.append(m.group(1).strip())
    return rules


def variant_rules(v, extra_file):
    return VARIANTS[v](extra_file)


def perturb(syl, pair, direction=None):
    """按音对改写一个音节；direction 为 0/1 时只用那个方向。改不了时返回 None。"""
    dirs = PAIRS[pair][1]
    idx = range(len(dirs)) if direction is None else [direction]
    for i in idx:
        pat, rep = dirs[i]
        if re.search(pat, syl):
            return re.sub(pat, rep, syl, count=1)
    return None


def to_py_rule(rule):
    """Rime 拼写运算 op/左/右/ → (op, 编译好的正则, Python 替换串)。只处理本研究用到的 derive、fuzz、abbrev、erase、xform。"""
    op, rest = rule.split("/", 1)
    if op == "erase":
        left = rest.rstrip("/")
        return op, re.compile(left), None
    left, right = rest[:-1].split("/", 1) if rest.endswith("/") else rest.split("/", 1)
    right = re.sub(r"\$(\d)", r"\\\1", right)
    return op, re.compile(left), right


def expand_spellings(syl, rules):
    """一个音节在这组 derive/fuzz 规则下能被打成的拼写（含自身），按规则顺序逐条作用于已有集合，与 Rime 的代数相同。
    返回 {拼写: 是否模糊}（fuzz 派生的标 True）。"""
    cur = {syl: False}
    for r in rules:
        op, rx, rep = to_py_rule(r)
        if op not in ("derive", "fuzz"):
            continue
        add = {}
        for s, fz in cur.items():
            if rx.search(s):
                t = rx.sub(rep, s, count=1)
                if t and t != s:
                    add.setdefault(t, fz or op == "fuzz")
        for t, fz in add.items():
            if t not in cur or (cur[t] and not fz):
                cur[t] = fz
    return cur


# ---------------------------------------------------------------- fuzzy_raw 的移植
_TONE = {"ā": "a", "á": "a", "ǎ": "a", "à": "a", "ē": "e", "é": "e", "ě": "e", "è": "e", "ī": "i", "í": "i",
         "ǐ": "i", "ì": "i", "ō": "o", "ó": "o", "ǒ": "o", "ò": "o", "ū": "u", "ú": "u", "ǔ": "u", "ù": "u",
         "ǖ": "u", "ǘ": "u", "ǚ": "u", "ǜ": "u", "ü": "u"}


def comment_syllables(cm):
    if not cm:
        return None
    cm = cm.replace("［", "").replace("］", "")
    o = "".join(_TONE.get(ch, ch if ord(ch) < 128 else "\x01") for ch in cm)
    cm = o.lower().replace("v", "u")
    if not re.fullmatch(r"[a-z' ]+", cm):
        return None
    sy = [[x] for x in re.findall(r"[a-z]+", cm)]
    return sy or None


def fuzzy_raw(comment, seg_input):
    """与 rerank_filter.cpp 的 fuzzy_raw 相同：输入段不能写成“各音节的前缀依次相接”时算模糊（含纠错、邻键容错）。
    这里只用注释里的读音（产品在没有注释时退回反查读音，探针输出总带注释）。"""
    sy = comment_syllables(comment)
    if not sy:
        return False
    seg = re.sub(r"[^a-z]", "", seg_input.lower()).replace("v", "u")
    if not seg:
        return False
    memo = {}

    def m(i, pos):
        k = (i, pos)
        if k in memo:
            return memo[k]
        if i >= len(sy):
            r = pos == len(seg)
        else:
            r = False
            for opt in sy[i]:
                for ln in range(1, len(opt) + 1):
                    if pos + ln <= len(seg) and seg[pos:pos + ln] == opt[:ln] and m(i + 1, pos + ln):
                        r = True
                        break
                if r:
                    break
        memo[k] = r
        return r

    return not m(0, 0)


# ---------------------------------------------------------------- 按音对归因（原型）
def _pair_spellings(syl, pairs):
    """音节在每个音对下的模糊拼法：{拼写: 音对}。只用单条规则（与 Rime derive 逐条作用的结果在这 11 对上一致，
    an/ang 与 ian/iang 这类重叠的对，归给先列出的那一对）。"""
    out = {}
    for p in pairs:
        for pat, rep in PAIRS[p][1]:
            if re.search(pat, syl):
                t = re.sub(pat, rep, syl, count=1)
                if t != syl:
                    out.setdefault(t, p)
    return out


def fuzzy_pairs(comment, seg_input, pairs=None):
    """把输入段对到候选读音上，返回用到的音对集合：
    set() = 精确匹配（含简拼前缀）；{音对…} = 只靠这些音对能对上；None = 音对解释不了（邻键纠错等）或没有读音。
    代价最小（用到的音对最少）的对法优先。产品里可以据此按音对分别扣分、按音对开关。"""
    pairs = pairs or list(PAIRS)
    sy = comment_syllables(comment)
    if not sy:
        return None
    seg = re.sub(r"[^a-z]", "", seg_input.lower()).replace("v", "u")
    memo = {}

    def m(i, pos):
        k = (i, pos)
        if k in memo:
            return memo[k]
        if i >= len(sy):
            r = frozenset() if pos == len(seg) else None
        else:
            r = None
            opts = [(sy[i][0], None)] + [(sp, p) for sp, p in _pair_spellings(sy[i][0], pairs).items()]
            for sp, p in opts:
                for ln in range(1, len(sp) + 1):
                    if pos + ln <= len(seg) and seg[pos:pos + ln] == sp[:ln]:
                        # 模糊拼法只在整段写出、或写出的部分已经越过原拼写的公共前缀时才算用到该音对
                        used = p is not None and not sy[i][0].startswith(sp[:ln])
                        rest = m(i + 1, pos + ln)
                        if rest is not None:
                            cand = rest | ({p} if used else set())
                            if r is None or len(cand) < len(r):
                                r = frozenset(cand)
            memo[k] = r
            return r
        memo[k] = r
        return r

    res = m(0, 0)
    return None if res is None else set(res)
