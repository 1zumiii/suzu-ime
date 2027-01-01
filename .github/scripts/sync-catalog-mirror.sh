#!/usr/bin/env bash
# 把词库目录、模型目录、Pleroma 名录及其引用的文件，以及语音识别模型同步到 Cloudflare R2 镜像（download.suzu-ime.com）。
# 文件按 SHA-256 存成 blob/<哈希>：客户端从 GitHub 或 Hugging Face 下载失败时按目录里的哈希改从镜像下载，下完照样核对哈希。
# 目录最后才上传到 catalog/，所以镜像上的目录引用的文件一定都已到位。
# 目录不缓存：EdgeOne 有节点不按 max-age 过期，旧目录会留好几天。
set -euo pipefail

: "${AWS_ACCESS_KEY_ID:?Missing R2 access key ID}"
: "${AWS_SECRET_ACCESS_KEY:?Missing R2 secret access key}"
[[ ${R2_ACCOUNT_ID:-} =~ ^[0-9a-f]{32}$ ]] || { echo 'Invalid R2 account ID.' >&2; exit 1; }

bucket=suzu-downloads
endpoint="https://${R2_ACCOUNT_ID}.r2.cloudflarestorage.com"
mkdir -p tmp
work_dir=$(mktemp -d "${PWD}/tmp/catalog-mirror.XXXXXX")
trap 'rm -r -- "$work_dir"' EXIT

s3() { aws --endpoint-url "$endpoint" --no-cli-pager s3api "$@" --bucket "$bucket"; }

uploaded=0
kept=0

# ensure_blob <下载地址> <sha256> <大小> <文件名>
ensure_blob() {
  local url=$1 sha=$2 size=$3 name=$4 key="blob/$2"
  [[ $url == https://* && $sha =~ ^[0-9a-f]{64}$ && $size =~ ^[0-9]+$ && $name =~ ^[A-Za-z0-9._-]+$ ]] \
    || { echo "Invalid catalog entry: $name" >&2; exit 1; }
  if s3 head-object --key "$key" > /dev/null 2>&1; then
    kept=$((kept + 1))
    return
  fi
  curl -fsSL --retry 3 --retry-all-errors -o "$work_dir/blob" "$url"
  local actual
  actual=$(sha256sum < "$work_dir/blob" | cut -d ' ' -f 1)
  if [[ $actual != "$sha" || ( $size -gt 0 && $(stat -c %s "$work_dir/blob") -ne $size ) ]]; then
    echo "Checksum or size mismatch: $name" >&2
    exit 1
  fi
  s3 put-object --key "$key" --body "$work_dir/blob" --if-none-match '*' \
    --content-type application/octet-stream --content-disposition "attachment; filename=$name" \
    --cache-control 'public, max-age=31536000, immutable' > /dev/null
  rm -f -- "$work_dir/blob"
  uploaded=$((uploaded + 1))
  echo "Mirrored $name"
}

# 词库包与附加词库。jq 的输出先写进文件：直接用 < <(jq …) 时 jq 出错不会触发 set -e，漏掉条目脚本仍报成功
jq -r '(.packs[], .addons[]) | [.url, (.sha256 | ascii_downcase), (.size // 0 | tostring)] | @tsv' dicts.json > "$work_dir/dicts.tsv"
while IFS=$'\t' read -r url sha size; do
  ensure_blob "$url" "$sha" "$size" "${url##*/}"
done < "$work_dir/dicts.tsv"

# 模型权重与词表：只认 IzumiThe3rd 名下固定 revision 的文件，与客户端的规则相同
jq -r '.models[] | [.repo, .revision, .file, (.sha256 | ascii_downcase), (.size | tostring),
                    (.vocab_sha256 | ascii_downcase), (.vocab_size | tostring)] | @tsv' models.json > "$work_dir/models.tsv"
while IFS=$'\t' read -r repo revision file sha size vocab_sha vocab_size; do
  [[ $repo == IzumiThe3rd/* && $revision =~ ^[0-9a-f]{40}$ ]] || { echo "Invalid model entry: $file" >&2; exit 1; }
  base="https://huggingface.co/$repo/resolve/$revision/$file"
  ensure_blob "$base" "$sha" "$size" "$file"
  ensure_blob "$base.vocab.txt" "$vocab_sha" "$vocab_size" "$file.vocab.txt"
done < "$work_dir/models.tsv"

# Pleroma 专家库：词表按名录的 vocab_remote 取，缺省为 <file>.vocab.txt，与客户端相同
jq -r '.models[] | [.repo, .revision, .file, (.sha256 | ascii_downcase), (.size | tostring),
                    (if (.vocab_remote // "") == "" then "\(.file).vocab.txt" else .vocab_remote end),
                    (.vocab_sha256 | ascii_downcase), (.vocab_size | tostring)] | @tsv' pleroma.json > "$work_dir/pleroma.tsv"
while IFS=$'\t' read -r repo revision file sha size vocab_remote vocab_sha vocab_size; do
  [[ $repo == IzumiThe3rd/* && $revision =~ ^[0-9a-f]{40}$ ]] || { echo "Invalid Pleroma entry: $file" >&2; exit 1; }
  base="https://huggingface.co/$repo/resolve/$revision"
  ensure_blob "$base/$file" "$sha" "$size" "$file"
  ensure_blob "$base/$vocab_remote" "$vocab_sha" "$vocab_size" "$vocab_remote"
done < "$work_dir/pleroma.tsv"

# 精排模型：只有一个文件，没有词表
jq -r '(.refiners // [])[] | [.repo, .revision, .file, (.sha256 | ascii_downcase), (.size | tostring)] | @tsv' \
  pleroma.json > "$work_dir/refiners.tsv"
while IFS=$'\t' read -r repo revision file sha size; do
  [[ $repo == IzumiThe3rd/* && $revision =~ ^[0-9a-f]{40}$ ]] || { echo "Invalid refiner entry: $file" >&2; exit 1; }
  url="https://huggingface.co/$repo/resolve/$revision/$file"
  # 名录可以先于权重公开。还下载不到时跳过，不影响其他文件，公开后下次同步补上
  curl -fsIL --retry 3 -o /dev/null "$url" || { echo "::warning::$file is not available yet, skipped"; continue; }
  ensure_blob "$url" "$sha" "$size" "$file"
done < "$work_dir/refiners.tsv"

# 语音输入的识别模型（TinyASR，固定 revision 的压缩包），与各端 VoiceFiles、VoiceModels 里写的哈希一致，换模型时一起改
voice_base=https://huggingface.co/TelegramMessenger/TinyASR/resolve/e536ec4abc61625b162a37275b9bdb6b23c1cc5d/models
ensure_blob "$voice_base/zh.tzf.gz" 533cd1ccf30fc6f4e0308dfa81f80f0323bacc51a927c1850a24e7a8e176bb59 37248428 zh.tzf.gz
ensure_blob "$voice_base/silero_vad.onnx.gz" 4f4fd094f7d05a852d037c5c190c91fd2c0b87047f4f788da63ad7322e7fbc13 1936861 silero_vad.onnx.gz

# 万象语法模型（amzxyz/rime-wanxiang-data 的 LTS 发布，CC BY 4.0）：按 GitHub 给出的哈希存成 blob，
# 并写 catalog/grammar.json，GitHub API 连不上时客户端从这里取大小和哈希
grammar_name=wanxiang-lts-zh-hans.gram
gh api repos/amzxyz/rime-wanxiang-data/releases/tags/LTS \
  --jq ".assets[] | select(.name == \"$grammar_name\") | {name, size, sha256: (.digest | ltrimstr(\"sha256:\")), updated_at}" \
  > "$work_dir/grammar.json"
jq -e '(.sha256 | test("^[0-9a-f]{64}$")) and .size > 1048576' "$work_dir/grammar.json" > /dev/null \
  || { echo 'Invalid grammar release metadata.' >&2; exit 1; }
ensure_blob "https://github.com/amzxyz/rime-wanxiang-data/releases/download/LTS/$grammar_name" \
  "$(jq -r .sha256 "$work_dir/grammar.json")" "$(jq -r .size "$work_dir/grammar.json")" "$grammar_name"
s3 put-object --key catalog/grammar.json --body "$work_dir/grammar.json" \
  --content-type 'application/json; charset=utf-8' --cache-control 'no-store' > /dev/null

# 词库各版本在上游仓库的提交时间：客户端比较词库新旧要用，GitHub API 连不上时读镜像上的这份。
# 取 dicts.json 历次版本里出现过的提交，已记下的不再查
s3 get-object --key catalog/commits.json "$work_dir/commits.json" > /dev/null 2>&1 || echo '{}' > "$work_dir/commits.json"
while IFS=$'\t' read -r slug sha; do
  [[ $slug =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ && $sha =~ ^[0-9a-f]{40}$ ]] || continue
  jq -e --arg sha "$sha" 'has($sha)' "$work_dir/commits.json" > /dev/null && continue
  date=$(gh api "repos/$slug/commits/$sha" --jq .commit.committer.date 2> /dev/null) || continue
  [[ $date =~ ^[0-9T:-]+Z$ ]] || continue
  jq --arg sha "$sha" --arg date "$date" '.[$sha] = $date' "$work_dir/commits.json" > "$work_dir/commits.next"
  mv "$work_dir/commits.next" "$work_dir/commits.json"
done < <(for rev in $(git log --format=%H -- dicts.json); do
           git show "$rev:dicts.json" | jq -r '.packs[]? | select(.repo and .commit)
             | [(.repo | sub("^https://github.com/"; "") | sub("\\.git$"; "")), .commit] | @tsv' 2> /dev/null || true
         done | sort -u)
s3 put-object --key catalog/commits.json --body "$work_dir/commits.json" \
  --content-type 'application/json; charset=utf-8' --cache-control 'no-store' > /dev/null

for catalog in dicts.json models.json; do
  s3 put-object --key "catalog/$catalog" --body "$catalog" \
    --content-type 'application/json; charset=utf-8' --cache-control 'no-store' > /dev/null
done
echo "Catalogs published: $uploaded files uploaded, $kept already mirrored."
