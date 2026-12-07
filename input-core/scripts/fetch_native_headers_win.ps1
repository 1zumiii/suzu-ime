param(
  [string]$DepsRoot = ""
)
# 原生候选流水线（-DSUZU_NATIVE_PIPELINE=ON）在 Windows 上要的头文件：
#   1. librime 1.18.0 源码（android/trime/app/src/main/jni/librime 子模块）与它的 deps/marisa-trie 子模块
#   2. boost 1.92.0 头文件：librime 1.18.0 官方 Windows 包用这个版本编译（action-versions.sh），signals2 等模板布局要一致
# boost 只解出 boost/ 目录，放在 <DepsRoot>/boost-1.92.0（本机默认 E:\Suzu\cache\boost-1.92.0），构建时用
# -DSUZU_BOOST_SOURCE_DIR 指向它。已存在就跳过，不要在别处另放一份。

$ErrorActionPreference = "Stop"

if (-not $DepsRoot) {
  $DepsRoot = if ($env:IME_DEPS) { $env:IME_DEPS } else { "E:\Suzu\cache" }
}
$RepoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent

$rimeSrc = "android/trime/app/src/main/jni/librime"
if (-not (Test-Path (Join-Path $RepoRoot "$rimeSrc/src/rime/engine.h"))) {
  & git -C $RepoRoot submodule update --init --depth 1 $rimeSrc
  if ($LASTEXITCODE -ne 0) { throw "librime 子模块初始化失败" }
}
if (-not (Test-Path (Join-Path $RepoRoot "$rimeSrc/deps/marisa-trie/include/marisa.h"))) {
  & git -C (Join-Path $RepoRoot $rimeSrc) submodule update --init --depth 1 deps/marisa-trie
  if ($LASTEXITCODE -ne 0) { throw "marisa-trie 子模块初始化失败" }
}

$BoostVersion = "1.92.0"
$BoostSha256 = "c4a3b310ddd2472416e091067166b0713be97c63f38c212c484ada022fd296ce"
$BoostDir = Join-Path $DepsRoot "boost-$BoostVersion"
if (Test-Path (Join-Path $BoostDir "boost/signals2.hpp")) {
  Write-Host "已存在：$BoostDir"
  exit 0
}
$tarball = "boost_$($BoostVersion.Replace('.', '_')).tar.gz"
$archive = Join-Path ([System.IO.Path]::GetTempPath()) $tarball
curl.exe -fL --retry 3 -o $archive "https://archives.boost.io/release/$BoostVersion/source/$tarball"
if ($LASTEXITCODE -ne 0) { throw "下载 boost $BoostVersion 失败" }
$actual = (Get-FileHash $archive -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actual -ne $BoostSha256) { throw "boost $BoostVersion SHA-256 不符：$actual" }
New-Item -ItemType Directory -Force -Path $BoostDir | Out-Null
$folder = "boost_$($BoostVersion.Replace('.', '_'))"
tar.exe -xzf $archive -C $BoostDir --strip-components=1 "$folder/boost"
if ($LASTEXITCODE -ne 0) { throw "解压 boost 头文件失败" }
Remove-Item -LiteralPath $archive
Write-Host "boost 头文件：$BoostDir"
