#!/usr/bin/env python3
"""生成 APK 自带的 Rime 方案与默认词库包，由 build_apk.sh 调用。

来源：rime-suzu 的一份导出（固定提交）。输出到 app/src/main/assets：
  shared/            方案、农历数据、默认配置，Trime 同步到共享目录。方案 ID 与主词典名都是 suzu
  rime/<词库目录>/    默认词库包，同步到用户目录；包的主词典与说明放在包目录里，由 App 启用时写到用户目录
  shared/opencc/     简繁词典，来自本仓库的 shared/opencc（三端同一份）
  shared/tables/     形码方案（五笔等），来自本仓库的 shared/tables（三端同一份）
  rime/opencc/       rime-suzu 的 emoji 等词表
  suzu_sources.txt   来源提交，状态页显示
  dicts.json         在线词库名录的内置副本
另外把每个词库包打成内容确定的 zip 放进 --pack-out（同样的提交总是得到同样的 sha256），发布到下载地址。
shared/ 每次重新生成。

方案里 Suzu 的 4 个 Lua 组件和全部方案工具（lua_*@*xxx）换成占位组件 suzu_native_*，由 C++ 实现（ime-140），
规则与 macos/scripts/stage_shared_data.sh 相同。方案的 Lua 脚本不打包，lua/ 目录里只留农历数据 lunar.db。

用法：gen_assets.py --rime-suzu <目录> --assets <目录> --pack <包名> --pack-out <目录> --sources <说明行>...
"""
import argparse
import os
import re
import shutil
import hashlib
import json
import subprocess
import sys
import zipfile

BASE = "rime_ice"          # rime-suzu 里的基座方案
SCHEMA = "suzu"
# 不进 APK：其他平台、文档、安装与工具脚本、词库（另行打包）、个人数据
EXCLUDE_TOP = {
    ".git", ".github", ".gitignore", ".DS_Store", "others", "windows", "llm-mac", "llm-android", "tools",
    "docs", "install", "install.ps1", "install.sh", "packs", "extras", "AGENTS.md", "LICENSE", "recipe.yaml",
    "squirrel.yaml", "squirrel.custom.yaml", "weasel.yaml", "build", "opencc", "dict_pack.lock",
    f"{BASE}.dict.yaml", "recent_words.tsv",
}
EXCLUDE_SUFFIX = (".userdb", ".gram", ".gguf", "luac.out")
PACK_URL = "https://github.com/1zumiii/rime-suzu/releases/download/dict-packs/{file}"
# 与 macos/scripts/stage_shared_data.sh 的 NATIVE_TOOLS 保持一致
NATIVE_TOOLS = (
    "filter:corrector filter:autocap_filter filter:v_filter filter:pin_cand_filter filter:cn_en_spacer "
    "filter:model_badge_filter filter:long_word_filter filter:reduce_english_filter filter:emoji_defer_filter "
    "filter:cold_word_drop.filter filter:search@radical_pinyin "
    "translator:date_translator translator:lunar translator:uuid translator:unicode translator:number_translator "
    "translator:calc_translator translator:ab_question_translator translator:force_gc "
    "processor:select_character processor:cold_word_drop.processor processor:digit_sep_cn"
).split()
# Suzu 自己的 4 个组件（行尾匹配，列表下标不变，按下标打的补丁照常生效）
NATIVE_SUZU = (
    (r"lua_filter@\*recent_boost_filter$", "suzu_native_slot@recent"),
    (r"lua_processor@\*ai_rerank_processor$", "suzu_native_processor@processor"),
    (r"lua_processor@\*ai_rerank_app_ctx$", "suzu_native_processor@app_ctx"),
    (r"lua_filter@\*ai_rerank_filter$", "suzu_native_slot@rerank"),
)
LUA_COMPONENT = re.compile(r"lua_(?:filter|processor|translator)@")


def fail(msg):
    sys.exit(f"gen_assets: {msg}")


def sub_once(pattern, repl, text, what, flags=re.M):
    text, n = re.subn(pattern, repl, text, count=1, flags=flags)
    if n != 1:
        fail(f"没有找到 {what}")
    return text


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def write(path, text):
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def clean_shared(shared):
    os.makedirs(shared, exist_ok=True)
    for name in os.listdir(shared):
        p = os.path.join(shared, name)
        shutil.rmtree(p) if os.path.isdir(p) and not os.path.islink(p) else os.remove(p)


def copy_config(src, shared):
    for name in sorted(os.listdir(src)):
        if name in EXCLUDE_TOP or name.startswith("README") or name.startswith("cn_dicts") or name.endswith(EXCLUDE_SUFFIX):
            continue
        s, d = os.path.join(src, name), os.path.join(shared, name)
        shutil.copytree(s, d) if os.path.isdir(s) else shutil.copy2(s, d)


def native_pipeline(shared):
    """把方案里的 lua_* 组件换成占位组件。每个工具在方案与 custom 里合计恰好出现 1 次，否则报错退出"""
    files = [os.path.join(shared, f"{SCHEMA}.schema.yaml"), os.path.join(shared, f"{SCHEMA}.custom.yaml")]
    texts = {f: read(f) for f in files}
    custom = files[1]
    n_suzu = 0
    for pat, slot in NATIVE_SUZU:
        texts[custom], n = re.subn(pat, slot, texts[custom], flags=re.M)
        n_suzu += n
    if n_suzu != 4:
        fail(f"{SCHEMA}.custom.yaml 里没找齐 Suzu 的 4 个 Lua 组件（找到 {n_suzu} 个），无法换成原生占位组件")
    for tool in NATIVE_TOOLS:
        kind, name = tool.split(":", 1)
        pat = re.compile(rf"lua_{kind}@\*{re.escape(name)}(?=\s|$)", re.M)
        slot = {"processor": f"suzu_native_processor@{name}", "translator": f"suzu_native_translator@{name}"}.get(
            kind, f"suzu_native_slot@{kind}:{name}")
        n = 0
        for f in files:
            texts[f], c = pat.subn(lambda _: slot, texts[f])
            n += c
        if n != 1:
            fail(f"方案里 lua_{kind}@*{name} 出现 {n} 次（应为 1 次），无法换成原生占位组件")
    for f in files:
        for i, line in enumerate(texts[f].splitlines(), 1):
            code = re.sub(r"(^|\s)#.*$", "", line)    # 注释里提到 lua_ 不算
            if LUA_COMPONENT.search(code):
                fail(f"{os.path.basename(f)}:{i} 还有没换掉的 Lua 组件：{line.strip()}")
        write(f, texts[f])
    return n_suzu + len(NATIVE_TOOLS)


def make_suzu(src, shared, schema_label):
    # 方案：改 ID，主翻译器与部首反查都用 suzu 词典
    text = read(os.path.join(shared, f"{BASE}.schema.yaml"))
    text = sub_once(rf"^(\s*schema_id:\s*){BASE}\b", rf"\g<1>{SCHEMA}", text, "schema_id")
    text = sub_once(r"^  name: .+$", lambda _: "  name: " + json.dumps(schema_label, ensure_ascii=False),
                    text, "方案显示名")
    text, n = re.subn(rf"^(\s*dictionary:\s*){BASE}\b", rf"\g<1>{SCHEMA}", text, flags=re.M)
    if n != 2:
        fail(f"方案里 dictionary: {BASE} 应有 2 处（主翻译器与部首反查），实际 {n} 处")
    # 在方案根上按路径应用补丁。若先合成到 .custom 的 patch 内，schema/name
    # 会先变成 schema: {name: ...}，后续应用时替换掉整个 schema 节点。
    text = text.replace("\n__patch:\n  - rime_ice.custom:/patch?\n  - suzu_pack:/patch?\n", "\n")
    # suzu_grammar.yaml 由 App 在关闭语法模型时写入用户目录，打开时删除；
    # suzu_dicts.yaml 是附加与外部词库的合并词库（translator/packs），由词库核心生成
    text += "\n__patch:\n  - suzu.custom:/patch?\n  - suzu_pack:/patch?\n  - suzu_dicts:/patch?\n  - suzu_model:/patch?\n  - suzu_grammar:/patch?\n  - suzu_rank:/patch?\n"
    write(os.path.join(shared, f"{SCHEMA}.schema.yaml"), text)
    os.remove(os.path.join(shared, f"{BASE}.schema.yaml"))

    # 补丁：手机专属的 overlay 追加到对应 custom 末尾；词库包的 lexicon_dir 由 App 写在用户目录的 suzu_pack.yaml
    for ov in sorted(os.listdir(os.path.join(src, "llm-android", "trime"))):
        if not ov.endswith(".overlay.yaml"):
            continue
        tgt = os.path.join(shared, ov[: -len(".overlay.yaml")] + ".custom.yaml")
        if not os.path.exists(tgt):
            fail(f"{ov} 没有对应的 custom 文件")
        text = read(tgt)
        write(tgt, text.rstrip("\n") + "\n" + read(os.path.join(src, "llm-android", "trime", ov)))
    custom = read(os.path.join(shared, f"{BASE}.custom.yaml"))
    write(os.path.join(shared, f"{SCHEMA}.custom.yaml"), custom)
    os.remove(os.path.join(shared, f"{BASE}.custom.yaml"))

    # 主题补丁（键盘布局、高度）
    for name in sorted(os.listdir(os.path.join(src, "llm-android", "trime"))):
        if name.endswith(".custom.yaml"):
            shutil.copy2(os.path.join(src, "llm-android", "trime", name), os.path.join(shared, name))

    # 方案列表只有 suzu；手机上不记忆 ascii_punct
    for name in ("default.yaml", "default.custom.yaml"):
        p = os.path.join(shared, name)
        text = read(p)
        text, n = re.subn(rf"^(\s*-\s*schema:\s*){BASE}\b", rf"\g<1>{SCHEMA}", text, flags=re.M)
        if n != 1:
            fail(f"{name} 的 schema_list 里应有 1 处 {BASE}，实际 {n} 处")
        if name == "default.custom.yaml":
            text = sub_once(r"^    - ascii_punct\n", "", text, "save_options 里的 ascii_punct")
        write(p, text)

    # 农历：C++ 的 reverse_lookup 先找用户目录再找 shared，lunar.db 留在 shared/lua/ 即可
    return native_pipeline(shared)


def keep_lunar_only(shared):
    """方案的 lua/ 目录只留农历数据（原生农历翻译器按 lua/lunar.db 反查），脚本不打包"""
    lua = os.path.join(shared, "lua")
    for name in os.listdir(lua):
        if name != "lunar.db":
            p = os.path.join(lua, name)
            shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)


def build_pack(src, pack, dest):
    """装一个包到 dest：cn_dicts_<包>/（含 pack.main.yaml、pack.lock）及 cn_dicts_<包>_cell/ 等"""
    tmp = dest + ".tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    into = f"cn_dicts_{pack}"
    subprocess.run([sys.executable, "-I", os.path.join(src, "tools", "dict_pack.py"), "install", pack,
                    "--rime-dir", tmp, "--into", into, "--schema", SCHEMA], check=True, stdout=subprocess.DEVNULL)
    os.makedirs(dest, exist_ok=True)
    for name in sorted(os.listdir(tmp)):
        if name.startswith(into):
            shutil.move(os.path.join(tmp, name), os.path.join(dest, name))
    # 主词典与锁文件随包放在包目录里，App 启用这个包时复制到用户目录
    shutil.move(os.path.join(tmp, f"{SCHEMA}.dict.yaml"), os.path.join(dest, into, "pack.main.yaml"))
    shutil.move(os.path.join(tmp, "dict_pack.lock"), os.path.join(dest, into, "pack.lock"))
    shutil.rmtree(tmp)


def zip_dir(root, out):
    """内容确定的 zip：条目排序、时间戳与权限固定"""
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for dirpath, dirnames, files in os.walk(root):
            dirnames.sort()
            for f in sorted(files):
                p = os.path.join(dirpath, f)
                info = zipfile.ZipInfo(os.path.relpath(p, root).replace(os.sep, "/"), (1980, 1, 1, 0, 0, 0))
                info.compress_type = zipfile.ZIP_DEFLATED
                info.external_attr = 0o644 << 16
                with open(p, "rb") as fh:
                    z.writestr(info, fh.read(), compresslevel=9)


def packs_table(src):
    with open(os.path.join(src, "packs", "packs.tsv"), encoding="utf-8") as f:
        rows = [l.rstrip("\n").split("\t") for l in f if l.strip() and not l.startswith("#")]
    head = rows[0]
    return [dict(zip(head, r)) for r in rows[1:]]


def make_packs(src, assets, default, pack_out):
    rime = os.path.join(assets, "rime")
    shutil.rmtree(rime, ignore_errors=True)
    build_pack(src, default, rime)
    shutil.copytree(os.path.join(src, "opencc"), os.path.join(rime, "opencc"))
    os.makedirs(pack_out, exist_ok=True)
    lines = []
    for row in packs_table(src):
        name = row["name"]
        work = os.path.join(pack_out, f".{name}")
        shutil.rmtree(work, ignore_errors=True)
        build_pack(src, name, work)
        file = f"{name}-{row['commit'][:12]}.zip"
        zip_dir(work, os.path.join(pack_out, file))
        shutil.rmtree(work)
        with open(os.path.join(pack_out, file), "rb") as fh:
            data = fh.read()
        title = re.split("[：（]", row.get("note", name))[0]
        lines.append("\t".join([name, title, row.get("license", ""), row["commit"], PACK_URL.format(file=file),
                                hashlib.sha256(data).hexdigest(), str(len(data))]))
    write(os.path.join(pack_out, "suzu_packs.tsv"), "name\ttitle\tlicense\tcommit\turl\tsha256\tsize\n" + "".join(l + "\n" for l in lines))
    return len(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--rime-suzu", required=True)
    ap.add_argument("--assets", required=True)
    ap.add_argument("--pack", default="frost")
    ap.add_argument("--pack-out", required=True)
    ap.add_argument("--sources", nargs="*", default=[])
    a = ap.parse_args()
    repo = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    catalog_file = os.path.join(repo, "dicts.json")
    catalog = json.loads(read(catalog_file))
    labels = {pack["id"]: pack.get("schema_label", pack["title"]) for pack in catalog["packs"]}
    if a.pack not in labels:
        fail(f"词库名录未登记默认包 {a.pack}")
    shared = os.path.join(a.assets, "shared")
    clean_shared(shared)
    copy_config(a.rime_suzu, shared)
    shutil.copytree(os.path.join(repo, "shared", "opencc"), os.path.join(shared, "opencc"))
    shutil.copytree(os.path.join(repo, "shared", "tables"), os.path.join(shared, "tables"), ignore=shutil.ignore_patterns("*.md"))
    # 英文词的中文替身（中英混输打分用），放在英文词典旁边
    if os.path.isdir(os.path.join(shared, "en_dicts")):
        shutil.copy2(os.path.join(repo, "shared", "en_gloss.txt"), os.path.join(shared, "en_dicts", "en_gloss.txt"))
    keep_lunar_only(shared)
    n_native = make_suzu(a.rime_suzu, shared, labels[a.pack])
    if not os.path.isfile(os.path.join(shared, "lua", "lunar.db")):
        fail("shared/lua/lunar.db 缺失，原生农历翻译器查不到数据")
    n_packs = make_packs(a.rime_suzu, a.assets, a.pack, a.pack_out)
    shutil.copy2(catalog_file, os.path.join(a.assets, "dicts.json"))
    previous_catalog = os.path.join(a.assets, "suzu_packs.tsv")
    if os.path.isfile(previous_catalog):
        os.remove(previous_catalog)
    write(os.path.join(a.assets, "suzu_sources.txt"), "".join(s + "\n" for s in a.sources + [f"词库包 {a.pack}"]))
    n = sum(len(fs) for _, _, fs in os.walk(shared))
    print(f"已生成：shared {n} 个文件，默认词库包 {a.pack}，可下载的包 {n_packs} 个（{a.pack_out}）；"
          + f"原生管线：替换 {n_native} 个组件")


if __name__ == "__main__":
    main()
