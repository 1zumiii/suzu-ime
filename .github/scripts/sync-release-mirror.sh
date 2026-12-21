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
edgeone_base=https://mirror.suzu-ime.com
replaced_names=()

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
    # 同一版本撤回后重新发布：手动触发并勾选覆盖时，换成发布页上的包。CDN 缓存在发布清单前按网址刷新
    echo "Replacing $name ($remote -> $expected)"
    replaced_names+=("$name")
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

# 安装包按一年 immutable 缓存：同名覆盖后必须先清两端 CDN 缓存，再发布指向新哈希的 latest.json
if (( ${#replaced_names[@]} > 0 )); then
  cf_urls=()
  eo_urls=()
  for name in "${replaced_names[@]}"; do
    cf_urls+=("$public_base/$name")
    eo_urls+=("$edgeone_base/$name")
  done

  if [[ -z ${CLOUDFLARE_ZONE_ID:-} || -z ${CLOUDFLARE_PURGE_TOKEN:-} ]]; then
    printf '::error::已覆盖同名安装包，但没有配置 CLOUDFLARE_ZONE_ID / CLOUDFLARE_PURGE_TOKEN，请在 Cloudflare 手动清除这些网址的缓存：%s\n' "${cf_urls[*]}"
    exit 1
  fi
  body=$(jq -n '{files: $ARGS.positional}' --args "${cf_urls[@]}")
  if ! curl -fsS -X POST "https://api.cloudflare.com/client/v4/zones/$CLOUDFLARE_ZONE_ID/purge_cache" \
      -H "Authorization: Bearer $CLOUDFLARE_PURGE_TOKEN" -H 'Content-Type: application/json' \
      --data "$body" | jq -e '.success' > /dev/null; then
    printf '::error::清除 Cloudflare 缓存失败，请手动清除：%s\n' "${cf_urls[*]}"
    exit 1
  fi
  echo "Purged the Cloudflare cache for ${#cf_urls[@]} replaced package(s)."

  if [[ -z ${EDGEONE_ZONE_ID:-} || -z ${TENCENTCLOUD_SECRET_ID:-} || -z ${TENCENTCLOUD_SECRET_KEY:-} ]]; then
    printf '::error::已覆盖同名安装包，但没有配置 EDGEONE_ZONE_ID / TENCENTCLOUD_SECRET_ID / TENCENTCLOUD_SECRET_KEY，请在 EdgeOne 手动清除这些网址的缓存：%s\n' "${eo_urls[*]}"
    exit 1
  fi
  eo_payload=$(jq -nc --arg zone "$EDGEONE_ZONE_ID" '{ZoneId: $zone, Type: "purge_url", Method: "invalidate", Targets: $ARGS.positional}' --args "${eo_urls[@]}")
  eo_host="teo.tencentcloudapi.com"
  eo_service="teo"
  eo_action="CreatePurgeTask"
  eo_version="2022-09-01"
  eo_ts=$(date -u +%s)
  eo_date=$(date -u -d "@$eo_ts" +%Y-%m-%d)
  eo_hash=$(printf '%s' "$eo_payload" | openssl dgst -sha256 | awk '{print $NF}')
  eo_canon="POST\n/\n\ncontent-type:application/json; charset=utf-8\nhost:${eo_host}\nx-tc-action:$(echo "$eo_action" | tr '[:upper:]' '[:lower:]')\n\ncontent-type;host;x-tc-action\n${eo_hash}"
  eo_canon_hash=$(printf '%b' "$eo_canon" | openssl dgst -sha256 | awk '{print $NF}')
  eo_scope="${eo_date}/${eo_service}/tc3_request"
  eo_str2sign="TC3-HMAC-SHA256\n${eo_ts}\n${eo_scope}\n${eo_canon_hash}"
  k_date=$(printf '%s' "$eo_date" | openssl dgst -sha256 -mac HMAC -macopt "key:TC3${TENCENTCLOUD_SECRET_KEY}" -binary | xxd -p -c 256)
  k_service=$(printf '%s' "$eo_service" | openssl dgst -sha256 -mac HMAC -macopt "hexkey:${k_date}" -binary | xxd -p -c 256)
  k_signing=$(printf '%s' "tc3_request" | openssl dgst -sha256 -mac HMAC -macopt "hexkey:${k_service}" -binary | xxd -p -c 256)
  eo_sig=$(printf '%b' "$eo_str2sign" | openssl dgst -sha256 -mac HMAC -macopt "hexkey:${k_signing}" | awk '{print $NF}')
  eo_auth="TC3-HMAC-SHA256 Credential=${TENCENTCLOUD_SECRET_ID}/${eo_scope}, SignedHeaders=content-type;host;x-tc-action, Signature=${eo_sig}"
  if ! curl -fsS -X POST "https://${eo_host}" \
      -H "Authorization: ${eo_auth}" \
      -H "Content-Type: application/json; charset=utf-8" \
      -H "Host: ${eo_host}" \
      -H "X-TC-Action: ${eo_action}" \
      -H "X-TC-Timestamp: ${eo_ts}" \
      -H "X-TC-Version: ${eo_version}" \
      --data "$eo_payload" | jq -e '.Response.Error == null' > /dev/null; then
    printf '::error::清除 EdgeOne 缓存失败，请手动清除：%s\n' "${eo_urls[*]}"
    exit 1
  fi
  echo "Purged the EdgeOne cache for ${#eo_urls[@]} replaced package(s)."
fi

# 带上发布页的标题和更新说明（客户端从镜像拿到更新时也能显示），说明过长时截断
gh api "repos/$repo/releases/tags/$tag" --jq '{title: (.name // ""), notes: ((.body // "")[:60000])}' > "$work_dir/release.json"
jq -n --arg version "$version" --argjson files "$files" --slurpfile release "$work_dir/release.json" \
  '{$version, title: $release[0].title, notes: $release[0].notes, $files}' > "$work_dir/latest.json"
s3 put-object --key latest.json --body "$work_dir/latest.json" \
  --content-type 'application/json; charset=utf-8' --cache-control 'no-store' > /dev/null
echo "Published the manifest for $version after verifying all four packages."
