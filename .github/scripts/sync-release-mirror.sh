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
replaced_names=()

for i in "${!names[@]}"; do
  name=${names[i]}
  listed=$(s3 list-objects-v2 --prefix "$name" --max-keys 1 --output json)
  if ! jq -e --arg name "$name" 'any(.Contents[]?; .Key == $name)' <<< "$listed" > /dev/null; then
    # 5 分钟缓存：平时发版正常吃 CDN，撤回同版本覆盖重发时 5 分钟内自动回源，不依赖各家 CDN 清缓存密钥
    s3 put-object --key "$name" --body "$work_dir/$name" --if-none-match '*' \
      --content-type "${types[i]}" --content-disposition "attachment; filename=$name" \
      --cache-control 'public, max-age=300' > /dev/null
  fi
  # Verify the bytes stored in R2, including packages already uploaded by hand.
  s3 get-object --key "$name" "$work_dir/remote" > /dev/null
  remote=$(sha256sum < "$work_dir/remote" | cut -d ' ' -f 1)
  expected=$(jq -r --arg id "${keys[i]}" '.[$id].sha256' <<< "$files")
  if [[ $remote != "$expected" && ${REPLACE:-false} == true ]]; then
    # 同一版本撤回后重新发布：手动触发并勾选覆盖时，换成发布页上的包
    echo "Replacing $name ($remote -> $expected)"
    replaced_names+=("$name")
    s3 put-object --key "$name" --body "$work_dir/$name" \
      --content-type "${types[i]}" --content-disposition "attachment; filename=$name" \
      --cache-control 'public, max-age=300' > /dev/null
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

if (( ${#replaced_names[@]} > 0 )); then
  echo "Replaced ${#replaced_names[@]} package(s) (${replaced_names[*]}). Cache-Control is 300s so CDN edges will refresh automatically."
fi

# 带上发布页的标题和更新说明（客户端从镜像拿到更新时也能显示），说明过长时截断
gh api "repos/$repo/releases/tags/$tag" --jq '{title: (.name // ""), notes: ((.body // "")[:60000])}' > "$work_dir/release.json"
jq -n --arg version "$version" --argjson files "$files" --slurpfile release "$work_dir/release.json" \
  '{$version, title: $release[0].title, notes: $release[0].notes, $files}' > "$work_dir/latest.json"
s3 put-object --key latest.json --body "$work_dir/latest.json" \
  --content-type 'application/json; charset=utf-8' --cache-control 'no-store' > /dev/null
echo "Published the manifest for $version after verifying all four packages."
