#!/bin/bash
# 确定性地组装 Suzu.app/Contents/SharedSupport：
#   - 基于 rime-suzu 的白霜/雾凇简体方案（rime_ice）
#   - 合并本仓库 rime/lua/ 的最新 Suzu AI Lua 脚本
#   - 从只读词库目录复制白霜/雾凇词典（cn_dicts、cn_dicts_cell、rime_ice.dict.yaml、suzu_pack.yaml）
#   - 将原 rime_ice.custom.yaml 转为 suzu_rime_ice.yaml，并在 rime_ice.schema.yaml 中通过 __patch 接入，
#     避免用户目录的 rime_ice.custom.yaml（或设置页写入的 __patch）遮蔽 Suzu 默认 AI 管线。
set -euo pipefail

if [[ $# -lt 4 ]]; then
  echo "用法: $0 <repo_root> <rime_config_dir> <dict_pack_dir> <out_shared_dir>" >&2
  exit 2
fi

REPO_ROOT="$1"
RIME_CONFIG_DIR="$2"
DICT_PACK_DIR="$3"
OUT_DIR="$4"

if [[ ! -f "$RIME_CONFIG_DIR/rime_ice.schema.yaml" ]]; then
  echo "错误：找不到方案目录中的 rime_ice.schema.yaml：$RIME_CONFIG_DIR" >&2
  exit 1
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

for d in opencc en_dicts lua; do
  if [[ -d "$RIME_CONFIG_DIR/$d" ]]; then
    cp -R "$RIME_CONFIG_DIR/$d" "$STAGE_TMP/$d"
  fi
done

# 2. 将 rime_ice.custom.yaml 存为 suzu_rime_ice.yaml，并接入 rime_ice.schema.yaml 的 __patch
if [[ -f "$RIME_CONFIG_DIR/rime_ice.custom.yaml" ]]; then
  cp -p "$RIME_CONFIG_DIR/rime_ice.custom.yaml" "$STAGE_TMP/suzu_rime_ice.yaml"
fi

# 原生候选流水线（ime-137，环境变量 SUZU_NATIVE_PIPELINE=1）：Suzu 的 4 个 Lua 组件与全部方案工具换成占位组件
# suzu_native_slot@*，列表下标不变，其余按下标打的补丁照常生效。input-core 看到占位组件就走原生流水线，
# 按占位组件的顺序建工具链（core/addons）。force_gc 仅给 librime-lua 做 GC，原生无需运行。
NATIVE_TOOLS=(
  filter:corrector filter:autocap_filter filter:v_filter filter:pin_cand_filter filter:cn_en_spacer
  filter:model_badge_filter filter:long_word_filter filter:reduce_english_filter filter:emoji_defer_filter
  filter:cold_word_drop.filter filter:search@radical_pinyin
  translator:date_translator translator:lunar translator:uuid translator:unicode translator:number_translator
  translator:calc_translator translator:ab_question_translator translator:force_gc
  processor:select_character processor:cold_word_drop.processor processor:digit_sep_cn
)
if [[ "${SUZU_NATIVE_PIPELINE:-0}" == "1" && -f "$STAGE_TMP/suzu_rime_ice.yaml" ]]; then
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
fi

# 改写 rime_ice.schema.yaml 顶部的 __patch 顺序：
#   suzu_rime_ice -> suzu_pack -> rime_ice.custom -> suzu_settings -> suzu_grammar
awk '
  BEGIN { in_patch = 0; replaced = 0 }
  /^__patch:/ && !replaced {
    print "__patch:"
    print "  - suzu_rime_ice:/patch?"
    print "  - suzu_pack:/patch?"
    print "  - rime_ice.custom:/patch?"
    print "  - suzu_settings:/patch?"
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

# 3. 覆盖本仓库 rime/lua/ 最新 Suzu AI Lua 组件
mkdir -p "$STAGE_TMP/lua"
for legacy in "$REPO_ROOT/rime/lua-legacy/"*.lua; do
  name="${legacy##*/}"
  if [[ ! -f "$REPO_ROOT/rime/lua/$name" ]]; then
    rm -f "$STAGE_TMP/lua/$name"
  fi
done
cp -p "$REPO_ROOT/rime/lua/"*.lua "$STAGE_TMP/lua/"

# 4. 只读复制白霜/雾凇简体词库
cp -R "$DICT_PACK_DIR/cn_dicts" "$STAGE_TMP/cn_dicts"
if [[ -d "$DICT_PACK_DIR/cn_dicts_cell" ]]; then
  cp -R "$DICT_PACK_DIR/cn_dicts_cell" "$STAGE_TMP/cn_dicts_cell"
fi
cp -p "$DICT_PACK_DIR/rime_ice.dict.yaml" "$STAGE_TMP/rime_ice.dict.yaml"
if [[ -f "$DICT_PACK_DIR/suzu_pack.yaml" ]]; then
  cp -p "$DICT_PACK_DIR/suzu_pack.yaml" "$STAGE_TMP/suzu_pack.yaml"
fi

# 5. 复制 Suzu macOS 前端默认配置
if [[ -f "$REPO_ROOT/macos/SuzuInput/Resources/suzu.yaml" ]]; then
  cp -p "$REPO_ROOT/macos/SuzuInput/Resources/suzu.yaml" "$STAGE_TMP/suzu.yaml"
fi

# 清理可能混入的 macOS 元数据文件
find "$STAGE_TMP" -name ".DS_Store" -delete

rm -rf "$OUT_DIR"
mv "$STAGE_TMP" "$OUT_DIR"
