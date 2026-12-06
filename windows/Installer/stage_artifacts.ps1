param(
  [Parameter(Mandatory = $true)][string]$X64BuildDir,
  [Parameter(Mandatory = $true)][string]$X86BuildDir,
  [Parameter(Mandatory = $true)][string]$SettingsOutDir,
  [Parameter(Mandatory = $true)][string]$StageDir
)

$ErrorActionPreference = "Stop"

if (Test-Path $StageDir) {
  Remove-Item -Recurse -Force $StageDir
}
New-Item -ItemType Directory -Force -Path `
  $StageDir, `
  (Join-Path $StageDir "x64"), `
  (Join-Path $StageDir "x86"), `
  (Join-Path $StageDir "settings"), `
  (Join-Path $StageDir "share") | Out-Null

$required = @(
  @{ Src = (Join-Path $X64BuildDir "SuzuServer\SuzuServer.exe"); Dst = (Join-Path $StageDir "SuzuServer.exe") },
  @{ Src = (Join-Path $X64BuildDir "SuzuControl\SuzuControl.dll"); Dst = (Join-Path $StageDir "SuzuControl.dll") },
  @{ Src = (Join-Path $X64BuildDir "SuzuTIP\SuzuTIP.dll"); Dst = (Join-Path $StageDir "x64\SuzuTIP.dll") },
  @{ Src = (Join-Path $X86BuildDir "SuzuTIP\SuzuTIP.dll"); Dst = (Join-Path $StageDir "x86\SuzuTIP.dll") }
)

foreach ($item in $required) {
  if (-not (Test-Path $item.Src)) { throw "Missing artifact: $($item.Src)" }
  Copy-Item -Path $item.Src -Destination $item.Dst -Force
}

if (-not (Test-Path (Join-Path $SettingsOutDir "SuzuSettings.exe"))) {
  throw "Missing SuzuSettings.exe in $SettingsOutDir"
}
Copy-Item -Path (Join-Path $SettingsOutDir "*") -Destination (Join-Path $StageDir "settings") -Recurse -Force
# Ensure SuzuControl.dll is also co-located with SuzuSettings.exe for P/Invoke.
Copy-Item -Path (Join-Path $X64BuildDir "SuzuControl\SuzuControl.dll") -Destination (Join-Path $StageDir "settings\SuzuControl.dll") -Force

Set-Content -Path (Join-Path $StageDir "share\README.txt") -Encoding utf8 `
  -Value "Suzu share directory placeholder (built-in dictionaries, schemas, and Lua resources)."

Write-Host "Staged Windows client artifacts into $StageDir"
