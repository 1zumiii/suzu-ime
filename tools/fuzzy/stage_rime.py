#!/usr/bin/env python3
"""组装模糊音评测用的 Rime 数据目录：同一份词库，按变体各生成一个方案（只改 speller/algebra）。

只做离线评测，不进产品。方案取自 rime-suzu（与打包脚本同一提交），去掉 Lua 组件与语法模型（探针不加载 Lua 插件）；
词库用白霜包（与 dicts.json 的默认包相同）。各变体方案的 schema_id 为 fz_<变体>，共用 rime_ice 词典，棱镜各编一份。

变体（与 tools/fuzzy/rules.py 的规则集同名）：
  base     官方拼写规则（不含模糊音、不含邻键容错）
  prod     官方 + algebra_extra.yaml 全部规则（现在的产品：derive 模糊音 8 条 + 邻键容错）
  d6       官方 + 产品的 8 条模糊音，derive（不含邻键容错，单独看模糊音）
  z6       同 d6，但用 fuzz（librime 的模糊拼写：类型 kFuzzySpelling，可信度 ln 0.5）
  dext     d6 再加 n/l、f/h、r/l、ian/iang、uan/uang（derive）
  zext     同 dext，用 fuzz
用法：python3 -I stage_rime.py <rime-suzu 目录> <白霜包解压目录> <输出目录> [变体…]
"""
import os
import re
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rules  # noqa: E402


def strip_lua(text):
    out = []
    for ln in text.split("\n"):
        if re.match(r"^\s*-\s*lua_(translator|filter|processor)@", ln):
            continue
        out.append(ln)
    return "\n".join(out)


def schema_for(base_text, variant, extra_rules):
    s = strip_lua(base_text)
    s = re.sub(r"^__patch:\n(  - .*\n)+", "", s, flags=re.M)
    s = s.replace('schema_id: rime_ice', 'schema_id: fz_%s' % variant, 1)
    s = re.sub(r'(\n  name: )[^\n]*', r'\1"fz_%s"' % variant, s, count=1)
    if extra_rules:
        # 追加在 speller 块（algebra 是它的最后一项）末尾，与 "speller/algebra/+" 补丁相同的位置
        i = s.index("\nspeller:\n")
        m = re.compile(r"\n(?=[A-Za-z_][^\n]*:)").search(s, i + 1)
        end = m.start() + 1 if m else len(s)
        while s[end - 2] == "\n":   # 插在块内最后一条规则之后，不留在空行后面
            end -= 1
        if "  algebra:" not in s[i:end]:
            raise SystemExit("找不到 speller/algebra")
        add = "".join("    - %s\n" % r for r in extra_rules)
        s = s[:end] + add + s[end:]
    return s


def main():
    if len(sys.argv) < 4:
        print(__doc__, file=sys.stderr)
        sys.exit(64)
    rs, pack, out = sys.argv[1], sys.argv[2], sys.argv[3]
    variants = sys.argv[4:] or list(rules.VARIANTS)
    shared = os.path.join(out, "shared")
    os.makedirs(shared, exist_ok=True)
    for name in ["default.yaml", "melt_eng.schema.yaml", "melt_eng.dict.yaml", "radical_pinyin.schema.yaml",
                 "radical_pinyin.dict.yaml", "custom_phrase.txt", "symbols_v.yaml", "symbols_caps_v.yaml"]:
        src = os.path.join(rs, name)
        if os.path.exists(src):
            shutil.copy(src, shared)
    for d in ["en_dicts", "opencc"]:
        if os.path.isdir(os.path.join(rs, d)):
            shutil.copytree(os.path.join(rs, d), os.path.join(shared, d), dirs_exist_ok=True)
    shutil.copytree(os.path.join(pack, "cn_dicts_frost"), os.path.join(shared, "cn_dicts"), dirs_exist_ok=True)
    shutil.copytree(os.path.join(pack, "cn_dicts_frost_cell"), os.path.join(shared, "cn_dicts_cell"), dirs_exist_ok=True)
    main_dict = open(os.path.join(shared, "cn_dicts", "pack.main.yaml"), encoding="utf-8").read()
    main_dict = re.sub(r"^name: suzu\r?$", "name: rime_ice", main_dict, flags=re.M)
    main_dict = main_dict.replace("cn_dicts_frost_cell/", "cn_dicts_cell/").replace("cn_dicts_frost/", "cn_dicts/")
    open(os.path.join(shared, "rime_ice.dict.yaml"), "w", encoding="utf-8").write(main_dict)
    base = open(os.path.join(rs, "rime_ice.schema.yaml"), encoding="utf-8").read()
    extra_file = os.path.join(rs, "algebra_extra.yaml")
    for v in variants:
        extra = rules.variant_rules(v, extra_file)
        open(os.path.join(shared, "fz_%s.schema.yaml" % v), "w", encoding="utf-8").write(schema_for(base, v, extra))
    # 与产品相同的翻译器补丁（rime_ice.custom.yaml 里与候选数相关的几项；语法模型不在本环境，不加）
    patch = ["patch:", "  translator/max_homophones: 7", "  translator/max_homographs: 7",
             "  translator/max_sentences: 16"]
    user = os.path.join(out, "user")
    os.makedirs(user, exist_ok=True)
    for v in variants:
        # 棱镜默认以词典命名，各变体共用 rime_ice 词典时会互相覆盖，须各用各的棱镜
        own = patch + ["  translator/prism: fz_%s" % v]
        open(os.path.join(user, "fz_%s.custom.yaml" % v), "w", encoding="utf-8").write("\n".join(own) + "\n")
    lst = "\n".join("    - schema: fz_%s" % v for v in variants)
    open(os.path.join(user, "default.custom.yaml"), "w", encoding="utf-8").write(
        "patch:\n  schema_list:\n%s\n  menu/page_size: 10\n" % lst)
    print("ok", variants, file=sys.stderr)


if __name__ == "__main__":
    main()
