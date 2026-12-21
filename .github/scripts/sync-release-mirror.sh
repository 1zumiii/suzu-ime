#!/usr/bin/env bash
set -euo pipefail

: "${AWS_ACCESS_KEY_ID:?Missing R2 access key ID}"
: "${AWS_SECRET_ACCESS_KEY:?Missing R2 secret access key}"
[[ ${R2_ACCOUNT_ID:-} =~ ^[0-9a-f]{32}$ ]] || { echo 'Invalid R2 account ID.' >&2; exit 1; }

bucket=suzu-downloads
repo=${GITHUB_REPOSITORY:?Missing GitHub repository}
endpoint="https://${R2_ACCOUNT_ID}.r2.cloudflarestorage.com"
mkdir -p tmp
work_dir=$(mktemp -d "${PWD}/tmp/release-mirror.XXXXXX")
trap 'rm -r -- "$work_dir"' EXIT

tag=$(gh api "repos/$repo/releases/latest" --jq .tag_name)
[[ $tag =~ ^Suzu-ime-v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo 'Unexpected stable release tag.' >&2; exit 1; }
version=${tag#Suzu-ime-}
keys=(mirror-macos mirror-windows mirror-android mirror-android-i8mm)
names=("suzu-macos-$version.pkg" "suzu-windows-$version-x64.exe" "suzu-android-$version-arm64.apk" "suzu-android-$version-arm64-i8mm.apk")
types=(application/octet-stream application/octet-stream application/vnd.android.package-archive application/vnd.android.package-archive)

patterns=()
for name in "${names[@]}"; do
  patterns+=(--pattern "$name" --pattern "$name.sha256")
done
gh release download "$tag" --repo "$repo" --dir "$work_dir" "${patterns[@]}"

files='{}'
for i in "${!names[@]}"; do
  name=${names[i]}
  if [[ ! -s $work_dir/$name || ! -s $work_dir/$name.sha256 ]]; then
    echo "Missing release file or checksum: $name" >&2
    exit 1
  fi
  expected=$(awk 'NR == 1 {print tolower($1)}' "$work_dir/$name.sha256")
  actual=$(sha256sum < "$work_dir/$name" | cut -d ' ' -f 1)
  if [[ ! $expected =~ ^[0-9a-f]{64}$ || $actual != "$expected" ]]; then
    echo "Invalid release checksum: $name" >&2
    exit 1
  fi
  files=$(jq -c --arg id "${keys[i]}" --arg name "$name" --arg sha256 "$actual" \
    '.[$id] = {$name, $sha256}' <<< "$files")
done

s3() { aws --endpoint-url "$endpoint" --no-cli-pager s3api "$@" --bucket "$bucket"; }
public_base=https://download.suzu-ime.com
replaced=()

for i in "${!names[@]}"; do
  name=${names[i]}
  listed=$(s3 list-objects-v2 --prefix "$name" --max-keys 1 --output json)
  if ! jq -e --arg name "$name" 'any(.Contents[]?; .Key == $name)' <<< "$listed" > /dev/null; then
    s3 put-object --key "$name" --body "$work_dir/$name" --if-none-match '*' \
      --content-type "${types[i]}" --content-disposition "attachment; filename=$name" \
      --cache-control 'public, max-age=31536000, immutable' > /dev/null
  fi
  # Verify the bytes stored in R2, including packages already uploaded by hand.
  s3 get-object --key "$name" "$work_dir/remote" > /dev/null
  remote=$(sha256sum < "$work_dir/remote" | cut -d ' ' -f 1)
  expected=$(jq -r --arg id "${keys[i]}" '.[$id].sha256' <<< "$files")
  if [[ $remote != "$expected" && ${REPLACE:-false} == true ]]; then
    # 同一版本撤回后重新发布：手动触发并勾选覆盖时，换成发布页上的包。CDN 缓存在清单发布后按网址刷新
    echo "Replacing $name ($remote -> $expected)"
    replaced+=("$public_base/$name")
    s3 put-object --key "$name" --body "$work_dir/$name" \
      --content-type "${types[i]}" --content-disposition "attachment; filename=$name" \
      --cache-control 'public, max-age=31536000, immutable' > /dev/null
    s3 get-object --key "$name" "$work_dir/remote" > /dev/null
    remote=$(sha256sum < "$work_dir/remote" | cut -d ' ' -f 1)
  fi
  if [[ $remote != "$expected" ]]; then
    echo "R2 checksum mismatch: $name" >&2
    exit 1
  fi
  echo "Verified $name"
done

if [[ $(gh api "repos/$repo/releases/latest" --jq .tag_name) != "$tag" ]]; then
  echo 'A newer release became current during sync. The current manifest is unchanged.'
  exit 0
fi

# 带上发布页的标题和更新说明（客户端从镜像拿到更新时也能显示），说明过长时截断
gh api "repos/$repo/releases/tags/$tag" --jq '{title: (.name // ""), notes: ((.body // "")[:60000])}' > "$work_dir/release.json"
jq -n --arg version "$version" --argjson files "$files" --slurpfile release "$work_dir/release.json" \
  '{$version, title: $release[0].title, notes: $release[0].notes, $files}' > "$work_dir/latest.json"
s3 put-object --key latest.json --body "$work_dir/latest.json" \
  --content-type 'application/json; charset=utf-8' --cache-control 'no-store' > /dev/null
echo "Published the manifest for $version after verifying all four packages."

# 安装包按一年 immutable 缓存：同名覆盖后不刷新，边缘节点仍给旧包，客户端按新清单校验会失败
if (( ${#replaced[@]} > 0 )); then
  if [[ -z ${CLOUDFLARE_ZONE_ID:-} || -z ${CLOUDFLARE_PURGE_TOKEN:-} ]]; then
    printf '::error::已覆盖同名安装包，但没有配置 CLOUDFLARE_ZONE_ID / CLOUDFLARE_PURGE_TOKEN，请在 Cloudflare 手动清除这些网址的缓存：%s\n' "${replaced[*]}"
    exit 1
  fi
  body=$(jq -n '{files: $ARGS.positional}' --args "${replaced[@]}")
  if ! curl -fsS -X POST "https://api.cloudflare.com/client/v4/zones/$CLOUDFLARE_ZONE_ID/purge_cache" \
      -H "Authorization: Bearer $CLOUDFLARE_PURGE_TOKEN" -H 'Content-Type: application/json' \
      --data "$body" | jq -e '.success' > /dev/null; then
    printf '::error::清除 CDN 缓存失败，请在 Cloudflare 手动清除：%s\n' "${replaced[*]}"
    exit 1
  fi
  echo "Purged the CDN cache for ${#replaced[@]} replaced package(s)."
fi
