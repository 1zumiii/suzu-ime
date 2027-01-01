#!/bin/bash
# 确定性地组装 Suzu.app/Contents/SharedSupport：
#   - 方案：从 rime-suzu 仓库导出 android/trime/rime-suzu.ref 固定的提交（与 Windows、安卓相同）
#   - Suzu 的组件与方案工具换成原生占位组件 suzu_native_*（由 input-core 的原生管线实现，不带 Lua 脚本）
#   - 词库：默认按本仓库 dicts.json 下载白霜包并核对 SHA-256（不读构建机 ~/Library/Rime）
#   - 将原 rime_ice.custom.yaml 转为 suzu_rime_ice.yaml，并在 rime_ice.schema.yaml 中通过 __patch 接入，
#     避免用户目录的 rime_ice.custom.yaml 遮蔽 Suzu 默认 AI 管线。
#
# 用法: stage_shared_data.sh <repo_root> <rime-suzu 仓库> <词库> <out_shared_dir> [词库包缓存目录]
#   <词库> 为 frost（默认白霜包）或含 cn_dicts 与 rime_ice.dict.yaml 的目录（开发用）。
#   环境变量 SUZU_RIME_SUZU_REF 可换提交；SUZU_ALLOW_UNPINNED_RIME_CONFIG=1 时第二个参数可以是任意方案目录（开发用）。
set -euo pipefail

if [[ $# -lt 4 ]]; then
  echo "用法: $0 <repo_root> <rime-suzu 仓库> <frost|词库目录> <out_shared_dir> [词库包缓存目录]" >&2
  exit 2
fi

REPO_ROOT="$1"
RIME_SUZU="$2"
DICT_PACK="$3"
OUT_DIR="$4"
DICT_CACHE="${5:-${OUT_DIR}.dict-cache}"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

# 0. 方案来源
if [[ -e "$RIME_SUZU/.git" ]]; then
  REF="${SUZU_RIME_SUZU_REF:-$(tr -d '[:space:]' < "$REPO_ROOT/android/trime/rime-suzu.ref")}"
  git -C "$RIME_SUZU" cat-file -e "$REF^{commit}" 2>/dev/null || git -C "$RIME_SUZU" fetch -q origin
  REV="$(git -C "$RIME_SUZU" rev-parse "$REF^{commit}")"
  mkdir -p "$WORK/rime"
  git -C "$RIME_SUZU" archive "$REV" | tar -x -C "$WORK/rime"
  RIME_CONFIG_DIR="$WORK/rime"
  RIME_SOURCE="rime-suzu $REV"
elif [[ "${SUZU_ALLOW_UNPINNED_RIME_CONFIG:-}" == 1 ]]; then
  RIME_CONFIG_DIR="$RIME_SUZU"
  RIME_SOURCE="unpinned $RIME_SUZU"
  echo "警告：方案未固定提交（$RIME_SUZU），不要用于发布" >&2
else
  echo "错误：$RIME_SUZU 不是 rime-suzu 仓库；开发试验可设 SUZU_ALLOW_UNPINNED_RIME_CONFIG=1" >&2
  exit 1
fi

if [[ ! -f "$RIME_CONFIG_DIR/rime_ice.schema.yaml" ]]; then
  echo "错误：找不到方案目录中的 rime_ice.schema.yaml：$RIME_SOURCE" >&2
  exit 1
fi
# 0.1.20 Windows 包用了缺这些项的旧配置，长句 AI 基本无效：缺了就不打包
for key in 'translator/max_sentences' 'llm_rerank:' 'nc_min_chars' 'long_sentence_keep'; do
  if ! grep -qF "$key" "$RIME_CONFIG_DIR/rime_ice.custom.yaml" 2>/dev/null; then
    echo "错误：$RIME_SOURCE 的 rime_ice.custom.yaml 缺少 $key，方案过旧或不适用于 Suzu 核心" >&2
    exit 1
  fi
done

# 0'. 词库来源：frost 按 dicts.json 取包、核对、改名成 rime_ice 词库
if [[ "$DICT_PACK" == frost ]]; then
  read -r PACK_URL PACK_SHA PACK_LABEL < <(python3 -I - "$REPO_ROOT/dicts.json" <<'PY' | tr -d '\r'
import json, sys
p = next(x for x in json.load(open(sys.argv[1], encoding="utf-8"))["packs"] if x["id"] == "frost")
print(p["url"], p["sha256"], p["schema_label"])
PY
)
  mkdir -p "$DICT_CACHE"
  ZIP="$DICT_CACHE/${PACK_URL##*/}"
  sha_of() { shasum -a 256 "$1" | cut -d' ' -f1; }
  if [[ ! -f "$ZIP" || "$(sha_of "$ZIP")" != "$PACK_SHA" ]]; then
    curl -fsSL -o "$ZIP.part" "$PACK_URL"
    mv "$ZIP.part" "$ZIP"
  fi
  if [[ "$(sha_of "$ZIP")" != "$PACK_SHA" ]]; then
    echo "错误：白霜词库包 SHA-256 不符：$ZIP" >&2
    exit 1
  fi
  unzip -q "$ZIP" -d "$WORK/pack"
  D="$WORK/dict"
  mkdir -p "$D"
  mv "$WORK/pack/cn_dicts_frost" "$D/cn_dicts"
  mv "$WORK/pack/cn_dicts_frost_cell" "$D/cn_dicts_cell"
  sed -e 's/^name: suzu\r\{0,1\}$/name: rime_ice/' -e 's/cn_dicts_frost/cn_dicts/g' "$D/cn_dicts/pack.main.yaml" > "$D/rime_ice.dict.yaml"
  rm "$D/cn_dicts/pack.main.yaml"
  mv "$D/cn_dicts/pack.lock" "$D/dict_pack.lock"
  printf 'patch:\n  schema/name: %s\n' "$PACK_LABEL" > "$D/suzu_pack.yaml"
  DICT_PACK_DIR="$D"
else
  DICT_PACK_DIR="$DICT_PACK"
  echo "警告：词库取自 ${DICT_PACK_DIR}，不是默认白霜包" >&2
fi
if [[ ! -d "$DICT_PACK_DIR/cn_dicts" || ! -f "$DICT_PACK_DIR/rime_ice.dict.yaml" ]]; then
  echo "错误：找不到简体词库（cn_dicts / rime_ice.dict.yaml）：$DICT_PACK_DIR" >&2
  exit 1
fi

STAGE_TMP="${OUT_DIR}.staging.$$"
rm -rf "$STAGE_TMP"
mkdir -p "$STAGE_TMP"

# 1. 复制方案基础配置文件
for f in \
  default.yaml \
  default.custom.yaml \
  rime_ice.schema.yaml \
  melt_eng.schema.yaml \
  melt_eng.dict.yaml \
  radical_pinyin.schema.yaml \
  radical_pinyin.dict.yaml \
  algebra_extra.yaml \
  custom_phrase.txt \
  symbols_v.yaml \
  symbols_caps_v.yaml
do
  if [[ -f "$RIME_CONFIG_DIR/$f" ]]; then
    cp -p "$RIME_CONFIG_DIR/$f" "$STAGE_TMP/$f"
  fi
done

for d in opencc en_dicts; do
  if [[ -d "$RIME_CONFIG_DIR/$d" ]]; then
    cp -R "$RIME_CONFIG_DIR/$d" "$STAGE_TMP/$d"
  fi
done
# 英文词的中文替身（中英混输打分用），放在英文词典旁边
if [[ -d "$STAGE_TMP/en_dicts" ]]; then
  cp -p "$REPO_ROOT/shared/en_gloss.txt" "$STAGE_TMP/en_dicts/en_gloss.txt"
fi
# 补齐简繁转换 OpenCC 数据（s2t.json + STCharacters/STPhrases.txt）
if [[ -d "$REPO_ROOT/shared/opencc" ]]; then
  mkdir -p "$STAGE_TMP/opencc"
  for f in "$REPO_ROOT/shared/opencc/"*; do
    [[ -f "$f" ]] || continue
    base="$(basename "$f")"
    [[ -f "$STAGE_TMP/opencc/$base" ]] || cp -p "$f" "$STAGE_TMP/opencc/$base"
  done
fi
# 形码方案（五笔等）：码表、方案与拆字
mkdir -p "$STAGE_TMP/tables"
for f in "$REPO_ROOT/shared/tables/"*.yaml "$REPO_ROOT/shared/tables/"*.txt; do
  [[ -f "$f" ]] && cp -p "$f" "$STAGE_TMP/tables/"
done
# 模型库名录：输入核心按它补上旧选择里没写的精排占比
cp -p "$REPO_ROOT/pleroma.json" "$STAGE_TMP/pleroma.json"
# 方案的 lua/ 目录里只有农历数据仍在用（原生农历翻译器按 lua/lunar.db 反查），脚本不带
if [[ -f "$RIME_CONFIG_DIR/lua/lunar.db" ]]; then
  mkdir -p "$STAGE_TMP/lua"
  cp -p "$RIME_CONFIG_DIR/lua/lunar.db" "$STAGE_TMP/lua/lunar.db"
fi

# 2. 将 rime_ice.custom.yaml 存为 suzu_rime_ice.yaml，并接入 rime_ice.schema.yaml 的 __patch
if [[ -f "$RIME_CONFIG_DIR/rime_ice.custom.yaml" ]]; then
  cp -p "$RIME_CONFIG_DIR/rime_ice.custom.yaml" "$STAGE_TMP/suzu_rime_ice.yaml"
fi

# 原生候选管线（ime-137）：Suzu 的 4 个 Lua 组件与全部方案工具换成占位组件 suzu_native_*，
# 列表下标不变，其余按下标打的补丁照常生效。input-core 按占位组件的顺序建工具链（core/addons）。
# force_gc 原来只给 librime-lua 做 GC，原生实现什么也不做。
NATIVE_TOOLS=(
  filter:corrector filter:autocap_filter filter:v_filter filter:pin_cand_filter filter:cn_en_spacer
  filter:model_badge_filter filter:long_word_filter filter:reduce_english_filter filter:emoji_defer_filter
  filter:cold_word_drop.filter filter:search@radical_pinyin
  translator:date_translator translator:lunar translator:uuid translator:unicode translator:number_translator
  translator:calc_translator translator:ab_question_translator translator:force_gc
  processor:select_character processor:cold_word_drop.processor processor:digit_sep_cn
)
if [[ ! -f "$STAGE_TMP/suzu_rime_ice.yaml" ]]; then
  echo "方案里没有 rime_ice.custom.yaml，无法接入 Suzu 的组件" >&2
  exit 1
fi
sed -i '' \
  -e 's/lua_filter@\*recent_boost_filter$/suzu_native_slot@recent/' \
  -e 's/lua_processor@\*ai_rerank_processor$/suzu_native_processor@processor/' \
  -e 's/lua_processor@\*ai_rerank_app_ctx$/suzu_native_processor@app_ctx/' \
  -e 's/lua_filter@\*ai_rerank_filter$/suzu_native_slot@rerank/' \
  "$STAGE_TMP/suzu_rime_ice.yaml"
if [[ "$(grep -cE 'suzu_native_(slot|processor)@[a-z_]*$' "$STAGE_TMP/suzu_rime_ice.yaml")" != "4" ]]; then
  echo "suzu_rime_ice.yaml 里没找齐 Suzu 的 4 个 Lua 组件，无法换成原生占位组件" >&2
  exit 1
fi
for tool in "${NATIVE_TOOLS[@]}"; do
  kind="${tool%%:*}"
  name="${tool#*:}"
  pat="lua_${kind}@\\*${name//./\\.}"
  case "$kind" in
    processor) slot="suzu_native_processor@${name}" ;;
    translator) slot="suzu_native_translator@${name}" ;;
    *) slot="suzu_native_slot@${kind}:${name}" ;;
  esac
  n=0
  for f in "$STAGE_TMP/rime_ice.schema.yaml" "$STAGE_TMP/suzu_rime_ice.yaml"; do
    c="$(grep -cE "${pat}([[:space:]]|\$)" "$f" || true)"
    if [[ "$c" != "0" ]]; then
      sed -i '' -E "s/${pat}([[:space:]]|\$)/${slot}\1/" "$f"
      n=$((n + c))
    fi
  done
  if [[ "$n" != "1" ]]; then
    echo "方案里 lua_${kind}@*${name} 出现 ${n} 次（应为 1 次），无法换成原生占位组件" >&2
    exit 1
  fi
done

# 换完以后方案里不能再有 lua_* 组件：不加载 librime-lua，留下的组件会静默失效
if sed -E 's/#.*//' "$STAGE_TMP/rime_ice.schema.yaml" "$STAGE_TMP/suzu_rime_ice.yaml" | grep -E 'lua_(processor|translator|filter|segmentor)@' >&2; then
  echo "方案里还有没换成原生占位组件的 lua_* 组件（见上），先在 core/addons 实现并加进 NATIVE_TOOLS" >&2
  exit 1
fi

# 改写 rime_ice.schema.yaml 顶部的 __patch 顺序：
#   suzu_rime_ice -> suzu_pack -> rime_ice.custom -> suzu_settings -> suzu_dicts -> suzu_grammar
#   suzu_dicts 是用户导入词库的合并词库（translator/packs），由输入核心生成
awk '
  BEGIN { in_patch = 0; replaced = 0 }
  /^__patch:/ && !replaced {
    print "__patch:"
    print "  - suzu_rime_ice:/patch?"
    print "  - suzu_pack:/patch?"
    print "  - rime_ice.custom:/patch?"
    print "  - suzu_settings:/patch?"
    print "  - suzu_dicts:/patch?"
    print "  - suzu_grammar:/patch?"
    in_patch = 1
    replaced = 1
    next
  }
  in_patch {
    if ($0 ~ /^[[:space:]]+-/ || $0 ~ /^[[:space:]]*#/) {
      next
    }
    in_patch = 0
  }
  { print }
' "$STAGE_TMP/rime_ice.schema.yaml" > "$STAGE_TMP/rime_ice.schema.yaml.new"
mv "$STAGE_TMP/rime_ice.schema.yaml.new" "$STAGE_TMP/rime_ice.schema.yaml"

# 3. 只读复制白霜/雾凇简体词库
cp -R "$DICT_PACK_DIR/cn_dicts" "$STAGE_TMP/cn_dicts"
if [[ -d "$DICT_PACK_DIR/cn_dicts_cell" ]]; then
  cp -R "$DICT_PACK_DIR/cn_dicts_cell" "$STAGE_TMP/cn_dicts_cell"
fi
cp -p "$DICT_PACK_DIR/rime_ice.dict.yaml" "$STAGE_TMP/rime_ice.dict.yaml"
if [[ -f "$DICT_PACK_DIR/suzu_pack.yaml" ]]; then
  cp -p "$DICT_PACK_DIR/suzu_pack.yaml" "$STAGE_TMP/suzu_pack.yaml"
fi
if [[ -f "$DICT_PACK_DIR/dict_pack.lock" ]]; then
  cp -p "$DICT_PACK_DIR/dict_pack.lock" "$STAGE_TMP/dict_pack.lock"
fi
printf '%s
' "$RIME_SOURCE" > "$STAGE_TMP/rime_config.source"

# 清理可能混入的 macOS 元数据文件
find "$STAGE_TMP" -name ".DS_Store" -delete

rm -rf "$OUT_DIR"
mv "$STAGE_TMP" "$OUT_DIR"
