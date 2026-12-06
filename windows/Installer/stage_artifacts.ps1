param(
  [Parameter(Mandatory = $true)][string]$X64BuildDir,
  [Parameter(Mandatory = $true)][string]$X86BuildDir,
  [Parameter(Mandatory = $true)][string]$SettingsOutDir,
  [Parameter(Mandatory = $true)][string]$StageDir,
  [string]$CoreDir = "",
  [string]$VcRedistDir = ""
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent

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

# Stage real input-core runtime DLLs (rime_llm.dll + rime.dll) when provided.
if ($CoreDir) {
  foreach ($dll in @("rime_llm.dll", "rime.dll")) {
    $srcDll = Join-Path $CoreDir $dll
    if (-not (Test-Path $srcDll)) { throw "Missing core DLL: $srcDll" }
    Copy-Item -Path $srcDll -Destination (Join-Path $StageDir $dll) -Force
  }
}

# Stage x64 VC++ CRT redistributable DLLs next to rime_llm.dll / rime.dll so the
# server runs on clean Windows machines without preinstalled VC++ Redistributable.
if (-not $VcRedistDir) {
  $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
  if (Test-Path $vswhere) {
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($vs) {
      $cand = Get-ChildItem "$vs\VC\Redist\MSVC" -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^\d+\.' } |
        Sort-Object Name -Descending |
        ForEach-Object {
          Get-ChildItem (Join-Path $_.FullName "x64") -Directory -Filter "Microsoft.VC*CRT" -ErrorAction SilentlyContinue
        } |
        Select-Object -First 1
      if ($cand) { $VcRedistDir = $cand.FullName }
    }
  }
}

if ($VcRedistDir -and (Test-Path $VcRedistDir)) {
  $crtDlls = @("vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "concrt140.dll")
  foreach ($crt in $crtDlls) {
    $srcCrt = Join-Path $VcRedistDir $crt
    if (Test-Path $srcCrt) {
      Copy-Item -Path $srcCrt -Destination (Join-Path $StageDir $crt) -Force
    }
  }
} else {
  throw "Could not locate x64 VC++ CRT redistributable directory. Pass -VcRedistDir explicitly."
}

if (-not (Test-Path (Join-Path $SettingsOutDir "SuzuSettings.exe"))) {
  throw "Missing SuzuSettings.exe in $SettingsOutDir"
}
if (-not (Test-Path (Join-Path $SettingsOutDir "coreclr.dll"))) {
  throw "SuzuSettings output is not self-contained (.NET 8 coreclr.dll missing in $SettingsOutDir). Use 'dotnet publish -r win-x64 --self-contained true'."
}

Copy-Item -Path (Join-Path $SettingsOutDir "*") -Destination (Join-Path $StageDir "settings") -Recurse -Force
# Ensure SuzuControl.dll is co-located with SuzuSettings.exe for P/Invoke.
Copy-Item -Path (Join-Path $X64BuildDir "SuzuControl\SuzuControl.dll") -Destination (Join-Path $StageDir "settings\SuzuControl.dll") -Force

# Stage shared resources (models.json + README + rime base assets if present).
$modelsJson = Join-Path $repoRoot "models.json"
if (Test-Path $modelsJson) {
  Copy-Item -Path $modelsJson -Destination (Join-Path $StageDir "share\models.json") -Force
}
Set-Content -Path (Join-Path $StageDir "share\README.txt") -Encoding utf8 `
  -Value "Suzu share directory (models.json, built-in dictionaries, schemas, and Lua resources)."

Write-Host "Staged Windows client artifacts into $StageDir (VcRedist=$VcRedistDir)"
