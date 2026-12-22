#!/usr/bin/env bash
# 把方寸画廊（1zumiii/suzu-gallery）的索引及其引用的外观包、预览图同步到 R2 镜像的 gallery/ 下，保持原来的相对路径。
# 客户端读不到 GitHub 上的索引时改读镜像上的，外观包照样核对 SHA-256 和官方签名。
# 用法：sync-gallery-mirror.sh <画廊仓库目录>
set -euo pipefail

: "${AWS_ACCESS_KEY_ID:?Missing R2 access key ID}"
: "${AWS_SECRET_ACCESS_KEY:?Missing R2 secret access key}"
[[ ${R2_ACCOUNT_ID:-} =~ ^[0-9a-f]{32}$ ]] || { echo 'Invalid R2 account ID.' >&2; exit 1; }
src=${1:?Missing gallery checkout}
catalog="$src/catalog.json"
jq -e '.schemaVersion == 1 and (.themes | type == "array")' "$catalog" > /dev/null || { echo 'Invalid gallery catalog.' >&2; exit 1; }

bucket=suzu-downloads
endpoint="https://${R2_ACCOUNT_ID}.r2.cloudflarestorage.com"
s3() { aws --endpoint-url "$endpoint" --no-cli-pager s3api "$@" --bucket "$bucket"; }
# jq 的输出先写进文件：直接用 < <(jq …) 时 jq 出错不会触发 set -e，漏掉条目脚本仍报成功
mkdir -p tmp
work_dir=$(mktemp -d "${PWD}/tmp/gallery-mirror.XXXXXX")
trap 'rm -r -- "$work_dir"' EXIT
jq -r '.themes[] | [.package.path, (.package.sha256 | ascii_downcase), (.package.size | tostring)] | @tsv' "$catalog" > "$work_dir/packages.tsv"
jq -r '[.themes[] | .package.path, (.previews // {} | .[])] + [.. | objects | .path? | strings] | unique | .[]' "$catalog" > "$work_dir/paths.txt"

# 外观包核对：索引里写的 SHA-256 要与仓库里的文件一致，不一致就整个不同步（先核对再上传，免得镜像上的旧索引指向被替换的包）
while IFS=$'\t' read -r path sha size; do
  [[ $(sha256sum < "$src/$path" | cut -d ' ' -f 1) == "$sha" && $(stat -c %s "$src/$path") == "$size" ]] \
    || { echo "Checksum or size mismatch: $path" >&2; exit 1; }
done < "$work_dir/packages.tsv"

uploaded=0
kept=0
# 索引里的外观包与预览图路径；只认仓库内的普通相对路径
while IFS= read -r path; do
  [[ $path =~ ^[A-Za-z0-9_][A-Za-z0-9._/-]*$ && $path != *..* ]] || { echo "Invalid path: $path" >&2; exit 1; }
  file="$src/$path"
  [[ -f $file && ! -L $file ]] || { echo "Missing file: $path" >&2; exit 1; }
  sha=$(sha256sum < "$file" | cut -d ' ' -f 1)
  key="gallery/$path"
  if [[ $(s3 head-object --key "$key" --query Metadata.sha256 --output text 2> /dev/null || true) == "$sha" ]]; then
    kept=$((kept + 1))
    continue
  fi
  case $path in
    *.zip) type=application/zip ;;
    *.png) type=image/png ;;
    *.jpg | *.jpeg) type=image/jpeg ;;
    *.webp) type=image/webp ;;
    *.gif) type=image/gif ;;
    *) type=application/octet-stream ;;
  esac
  s3 put-object --key "$key" --body "$file" --content-type "$type" --metadata "sha256=$sha" \
    --cache-control 'public, max-age=3600' > /dev/null
  uploaded=$((uploaded + 1))
  echo "Mirrored $path"
done < "$work_dir/paths.txt"


# 索引不缓存，原因同 sync-catalog-mirror.sh
s3 put-object --key gallery/catalog.json --body "$catalog" \
  --content-type 'application/json; charset=utf-8' --cache-control 'no-store' > /dev/null
echo "Gallery: $uploaded files uploaded, $kept already mirrored."
