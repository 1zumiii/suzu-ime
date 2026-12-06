param(
  [string]$DepsRoot = ""
)

$ErrorActionPreference = "Stop"

$Version = "1.18.0"
$Asset = "rime-$Version-Windows-msvc-x64.7z"
$Sha256 = "a10f0adabbe4aff889ce9555f9ebea9857d2ce565e25246efe9c9d878d3cbad7"
$Url = "https://github.com/rime/librime/releases/download/$Version/$Asset"

if (-not $DepsRoot) {
  if ($env:IME_DEPS) {
    $DepsRoot = $env:IME_DEPS
  } else {
    $DepsRoot = "E:\Suzu\cache\ime-deps"
  }
}

$Dest = Join-Path $DepsRoot "librime-$Version-win-x64"
if (Test-Path (Join-Path $Dest "dist\include\rime_api.h")) {
  Write-Host "已存在：$Dest"
  exit 0
}

$RepoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$DlDir = Join-Path $RepoRoot "tmp\librime-download"
New-Item -ItemType Directory -Force -Path $DlDir | Out-Null

$Archive = Join-Path $DlDir $Asset
if (-not (Test-Path $Archive)) {
  curl.exe -fL --retry 3 -o "$Archive.part" $Url
  if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
  Move-Item -Force "$Archive.part" $Archive
}

$Actual = (Get-FileHash $Archive -Algorithm SHA256).Hash.ToLowerInvariant()
if ($Actual -ne $Sha256) {
  throw "SHA-256 mismatch for ${Asset}: expected $Sha256, got $Actual"
}

$PartDir = "$Dest.part"
if (Test-Path $PartDir) { Remove-Item -Recurse -Force $PartDir }
New-Item -ItemType Directory -Force -Path $PartDir | Out-Null

tar.exe -xf $Archive -C $PartDir
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if (Test-Path $Dest) { Remove-Item -Recurse -Force $Dest }
Move-Item -Force $PartDir $Dest
Remove-Item -Force $Archive -ErrorAction SilentlyContinue
Write-Host "已解到：$Dest"
