param(
  [Parameter(Mandatory = $true)][string]$X64BuildDir,
  [Parameter(Mandatory = $true)][string]$X86BuildDir,
  [Parameter(Mandatory = $true)][string]$SettingsOutDir,
  [Parameter(Mandatory = $true)][string]$StageDir,
  [string]$CoreDir = "",
  [string]$VcRedistDir = "",
  [string]$RimeConfigDir = "",
  [string]$DictPackDir = ""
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

# Stage shared resources (models.json + optional full Rime schema/dict/Lua assets).
$shareDir = Join-Path $StageDir "share"
$modelsJson = Join-Path $repoRoot "models.json"
if (Test-Path $modelsJson) {
  Copy-Item -Path $modelsJson -Destination (Join-Path $shareDir "models.json") -Force
}

if ($RimeConfigDir -and $DictPackDir) {
  if (-not (Test-Path (Join-Path $RimeConfigDir "rime_ice.schema.yaml"))) {
    throw "Missing rime_ice.schema.yaml in $RimeConfigDir"
  }
  if (-not (Test-Path (Join-Path $DictPackDir "cn_dicts")) -or -not (Test-Path (Join-Path $DictPackDir "rime_ice.dict.yaml"))) {
    throw "Missing cn_dicts or rime_ice.dict.yaml in $DictPackDir"
  }

  $baseFiles = @(
    "default.yaml", "default.custom.yaml", "rime_ice.schema.yaml",
    "melt_eng.schema.yaml", "melt_eng.dict.yaml",
    "radical_pinyin.schema.yaml", "radical_pinyin.dict.yaml",
    "algebra_extra.yaml", "custom_phrase.txt",
    "symbols_v.yaml", "symbols_caps_v.yaml"
  )
  foreach ($f in $baseFiles) {
    $src = Join-Path $RimeConfigDir $f
    if (Test-Path $src) { Copy-Item -Path $src -Destination (Join-Path $shareDir $f) -Force }
  }
  foreach ($d in @("opencc", "en_dicts", "lua")) {
    $srcD = Join-Path $RimeConfigDir $d
    if (Test-Path $srcD) { Copy-Item -Path $srcD -Destination (Join-Path $shareDir $d) -Recurse -Force }
  }
  $customYaml = Join-Path $RimeConfigDir "rime_ice.custom.yaml"
  if (Test-Path $customYaml) {
    Copy-Item -Path $customYaml -Destination (Join-Path $shareDir "suzu_rime_ice.yaml") -Force
  }
  # Wire suzu_rime_ice -> suzu_pack -> rime_ice.custom -> suzu_settings -> suzu_grammar into rime_ice.schema.yaml
  $schemaPath = Join-Path $shareDir "rime_ice.schema.yaml"
  if (Test-Path $schemaPath) {
    $rawLines = Get-Content -Path $schemaPath -Encoding UTF8
    $outLines = New-Object System.Collections.Generic.List[string]
    $inPatch = $false
    $replaced = $false
    foreach ($ln in $rawLines) {
      if (-not $replaced -and $ln -match '^__patch:\s*$') {
        $outLines.Add('__patch:')
        $outLines.Add('  - suzu_rime_ice:/patch?')
        $outLines.Add('  - suzu_pack:/patch?')
        $outLines.Add('  - rime_ice.custom:/patch?')
        $outLines.Add('  - suzu_settings:/patch?')
        $outLines.Add('  - suzu_appearance:/patch?')
        $outLines.Add('  - suzu_grammar:/patch?')
        $inPatch = $true
        $replaced = $true
        continue
      }
      if ($inPatch) {
        if ($ln -match '^\s+-' -or $ln -match '^\s*#') { continue }
        $inPatch = $false
      }
      $outLines.Add($ln)
    }
    if (-not $replaced) {
      $outLines.Add('')
      $outLines.Add('__patch:')
      $outLines.Add('  - suzu_rime_ice:/patch?')
      $outLines.Add('  - suzu_pack:/patch?')
      $outLines.Add('  - rime_ice.custom:/patch?')
      $outLines.Add('  - suzu_settings:/patch?')
      $outLines.Add('  - suzu_appearance:/patch?')
      $outLines.Add('  - suzu_grammar:/patch?')
    }
    $outLines | Set-Content -Path $schemaPath -Encoding UTF8
  }
  # Overlay latest Suzu AI Lua scripts from repo rime/lua/
  $repoLua = Join-Path $repoRoot "rime\lua"
  if (Test-Path $repoLua) {
    New-Item -ItemType Directory -Force -Path (Join-Path $shareDir "lua") | Out-Null
    Copy-Item -Path (Join-Path $repoLua "*.lua") -Destination (Join-Path $shareDir "lua") -Force
  }
  # Copy dictionary pack (cn_dicts, cn_dicts_cell, rime_ice.dict.yaml, suzu_pack.yaml)
  Copy-Item -Path (Join-Path $DictPackDir "cn_dicts") -Destination (Join-Path $shareDir "cn_dicts") -Recurse -Force
  if (Test-Path (Join-Path $DictPackDir "cn_dicts_cell")) {
    Copy-Item -Path (Join-Path $DictPackDir "cn_dicts_cell") -Destination (Join-Path $shareDir "cn_dicts_cell") -Recurse -Force
  }
  Copy-Item -Path (Join-Path $DictPackDir "rime_ice.dict.yaml") -Destination (Join-Path $shareDir "rime_ice.dict.yaml") -Force
  if (Test-Path (Join-Path $DictPackDir "suzu_pack.yaml")) {
    Copy-Item -Path (Join-Path $DictPackDir "suzu_pack.yaml") -Destination (Join-Path $shareDir "suzu_pack.yaml") -Force
  }
  Write-Host "Staged full Rime schema, dictionaries, and Suzu Lua into $shareDir"
}

Set-Content -Path (Join-Path $shareDir "README.txt") -Encoding utf8 `
  -Value "Suzu share directory (models.json, built-in dictionaries, schemas, and Lua resources)."

Write-Host "Staged Windows client artifacts into $StageDir (VcRedist=$VcRedistDir)"
