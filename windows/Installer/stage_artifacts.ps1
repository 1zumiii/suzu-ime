param(
  [Parameter(Mandatory = $true)][string]$X64BuildDir,
  [Parameter(Mandatory = $true)][string]$X86BuildDir,
  [Parameter(Mandatory = $true)][string]$SettingsOutDir,
  [Parameter(Mandatory = $true)][string]$StageDir,
  [string]$CoreDir = "",
  [string]$VcRedistDir = "",
  # Rime config: release builds pass -RimeSuzuRepo; the script exports the rime-suzu commit pinned by
  # android/trime/rime-suzu.ref (same as Android). -RimeConfigDir is for development only and needs
  # -AllowUnpinnedRimeConfig. With neither, no Rime config is staged (CI, integration tests).
  [string]$RimeSuzuRepo = "",
  [string]$RimeSuzuRef = "",
  [string]$RimeConfigDir = "",
  [switch]$AllowUnpinnedRimeConfig,
  [string]$DictPackDir = "",
  [string]$DictPackArchive = "",
  # 内置候选字体（霞鹜新晰黑）。不传就按固定地址下载；两种都核对 sha256。
  [string]$BundledFontFile = "",
  # 装好后让已打开的软件也换上新的输入法内核。只给本机试装的开发包用，正式版不加：软件重启后才换。
  [switch]$HotSwitch
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent

$rimeSource = ""
$rimeExport = ""
if ($RimeSuzuRepo) {
  if ($RimeConfigDir) { throw "-RimeSuzuRepo and -RimeConfigDir are mutually exclusive" }
  if (-not $RimeSuzuRef) {
    $RimeSuzuRef = (Get-Content (Join-Path $repoRoot "android\trime\rime-suzu.ref") -Raw).Trim()
  }
  & git -C $RimeSuzuRepo cat-file -e "$RimeSuzuRef^{commit}" 2>$null
  if ($LASTEXITCODE -ne 0) {
    & git -C $RimeSuzuRepo fetch -q origin
    & git -C $RimeSuzuRepo cat-file -e "$RimeSuzuRef^{commit}"
    if ($LASTEXITCODE -ne 0) { throw "rime-suzu commit $RimeSuzuRef not found in $RimeSuzuRepo" }
  }
  $rev = (& git -C $RimeSuzuRepo rev-parse "$RimeSuzuRef^{commit}").Trim()
  $rimeExport = Join-Path ([System.IO.Path]::GetTempPath()) ("suzu-rime-" + [guid]::NewGuid())
  New-Item -ItemType Directory -Path $rimeExport | Out-Null
  $tar = Join-Path $rimeExport "src.tar"
  & git -C $RimeSuzuRepo archive -o $tar $rev
  if ($LASTEXITCODE -ne 0) { throw "git archive $rev failed" }
  & tar.exe -xf $tar -C $rimeExport
  if ($LASTEXITCODE -ne 0) { throw "extracting rime-suzu $rev failed" }
  Remove-Item -LiteralPath $tar
  $RimeConfigDir = $rimeExport
  $rimeSource = "rime-suzu $rev"
} elseif ($RimeConfigDir) {
  if (-not $AllowUnpinnedRimeConfig) {
    throw "-RimeConfigDir is not pinned to a rime-suzu commit. Use -RimeSuzuRepo (pinned by android/trime/rime-suzu.ref), or add -AllowUnpinnedRimeConfig for a development build."
  }
  $rimeSource = "unpinned " + (Resolve-Path -LiteralPath $RimeConfigDir).Path
  Write-Warning "Staging unpinned Rime config from $RimeConfigDir; do not release this build."
}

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
  @{ Src = (Join-Path $X64BuildDir "SuzuSetup\SuzuSetup.exe"); Dst = (Join-Path $StageDir "SuzuSetup.exe") },
  @{ Src = (Join-Path $X64BuildDir "SuzuMcp\SuzuMcp.exe"); Dst = (Join-Path $StageDir "SuzuMcp.exe") },
  @{ Src = (Join-Path $X64BuildDir "SuzuControl\SuzuControl.dll"); Dst = (Join-Path $StageDir "SuzuControl.dll") },
  @{ Src = (Join-Path $X64BuildDir "SuzuTIP\SuzuTIP.dll"); Dst = (Join-Path $StageDir "x64\SuzuTIP.dll") },
  @{ Src = (Join-Path $X86BuildDir "SuzuTIP\SuzuTIP.dll"); Dst = (Join-Path $StageDir "x86\SuzuTIP.dll") }
)

foreach ($item in $required) {
  if (-not (Test-Path $item.Src)) { throw "Missing artifact: $($item.Src)" }
  Copy-Item -Path $item.Src -Destination $item.Dst -Force
}

# 输入法内核按内容的哈希命名，外壳按 current.txt 选用（见 SuzuTIP\src\core_api.h）
foreach ($a in @(@{ Dir = $X64BuildDir; Name = "x64" }, @{ Dir = $X86BuildDir; Name = "x86" })) {
  $src = Join-Path $a.Dir "SuzuTIP\SuzuTipCore.dll"
  if (-not (Test-Path $src)) { throw "Missing artifact: $src" }
  $dst = Join-Path $StageDir $a.Name
  Get-ChildItem $dst -Filter "SuzuTipCore-*.dll" | Remove-Item -Force
  $core = "SuzuTipCore-$((Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash.Substring(0, 12).ToLowerInvariant()).dll"
  Copy-Item -LiteralPath $src -Destination (Join-Path $dst $core) -Force
  [IO.File]::WriteAllText((Join-Path (Resolve-Path $dst).ProviderPath "current.txt"), "current=$core`r`nhot_switch=$([int][bool]$HotSwitch)`r`n")
}

# Stage the real input core when provided.
if ($CoreDir) {
  $srcDll = Join-Path $CoreDir "rime_llm.dll"
  if (-not (Test-Path $srcDll)) { throw "Missing core DLL: $srcDll" }
  Copy-Item -Path $srcDll -Destination (Join-Path $StageDir "rime_llm.dll") -Force
  # 语音输入的识别进程。构建核心时给了 SUZU_TINYASR_LIB 才有，没有时设置里不显示语音输入
  $voice = Get-ChildItem $CoreDir -Recurse -Filter "suzu-voice.exe" -File | Select-Object -First 1
  if ($voice) { Copy-Item -LiteralPath $voice.FullName -Destination (Join-Path $StageDir "suzu-voice.exe") -Force }
  else { Write-Warning "suzu-voice.exe not found in $CoreDir; this build has no voice input." }
}

# Stage x64 VC++ CRT redistributable DLLs next to rime_llm.dll so the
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
  throw "SuzuSettings output is not self-contained (.NET coreclr.dll missing in $SettingsOutDir). Use 'dotnet publish -r win-x64 --self-contained true'."
}

Copy-Item -Path (Join-Path $SettingsOutDir "*") -Destination (Join-Path $StageDir "settings") -Recurse -Force
# Ensure SuzuControl.dll is co-located with SuzuSettings.exe for P/Invoke.
Copy-Item -Path (Join-Path $X64BuildDir "SuzuControl\SuzuControl.dll") -Destination (Join-Path $StageDir "settings\SuzuControl.dll") -Force

# Stage shared resources (models.json + optional full Rime schema and dictionaries).
$shareDir = Join-Path $StageDir "share"
$modelsJson = Join-Path $repoRoot "models.json"
if (Test-Path $modelsJson) {
  Copy-Item -Path $modelsJson -Destination (Join-Path $shareDir "models.json") -Force
}
# pleroma.json: model library catalog for Syzygy (two-model) inference (shared with Android and macOS)
$pleromaJson = Join-Path $repoRoot "pleroma.json"
if (Test-Path $pleromaJson) {
  Copy-Item -Path $pleromaJson -Destination (Join-Path $shareDir "pleroma.json") -Force
}
# dicts.json: catalog of built-in add-on dictionaries for the Settings dictionary page (shared with Android and macOS)
$dictsJson = Join-Path $repoRoot "dicts.json"
if (Test-Path $dictsJson) {
  Copy-Item -Path $dictsJson -Destination (Join-Path $shareDir "dicts.json") -Force
}

# 绘境“添加元素”里的 3D 模型，候选窗和设置预览从 share\scenes 读取。场景主题不随包自带，从方寸画廊下载
$scenesDir = Join-Path $shareDir "scenes"
New-Item -ItemType Directory -Force -Path $scenesDir | Out-Null
Copy-Item -Path (Join-Path $repoRoot "core\render\themes\*") -Include "*.glb" -Destination $scenesDir -Force

# 内置候选字体：霞鹜新晰黑 v1.309（IPA Font License 1.0，原样再分发须附许可证）。
# 候选窗和设置预览从 share\fonts 私下加载，不装进系统字体目录。
$fontUrl = "https://github.com/lxgw/LxgwNeoXiHei/releases/download/v1.309/LXGWNeoXiHei.ttf"
$fontSha256 = "2E938517D1BB2D23C452829BAC6C2830A4577D9EEBBAD22445C5C4191EB4308F"
$fontsDir = Join-Path $shareDir "fonts"
New-Item -ItemType Directory -Force -Path $fontsDir | Out-Null
$fontDst = Join-Path $fontsDir "LXGWNeoXiHei.ttf"
if ($BundledFontFile) {
  Copy-Item -LiteralPath $BundledFontFile -Destination $fontDst -Force
} else {
  Invoke-WebRequest -UseBasicParsing -Uri $fontUrl -OutFile $fontDst
}
if ((Get-FileHash -LiteralPath $fontDst -Algorithm SHA256).Hash -ne $fontSha256) {
  throw "LXGWNeoXiHei.ttf sha256 mismatch"
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot "fonts\LXGWNeoXiHei-LICENSE.md") -Destination (Join-Path $fontsDir "LXGWNeoXiHei-LICENSE.md") -Force

# 像素字体：缝合像素 10px、12px（SIL OFL 1.1），与 Mac 用同一份文件
$pixelFonts = Join-Path $repoRoot "macos\Shared\Resources\Fonts"
foreach ($px in 10, 12) {
  Copy-Item -LiteralPath (Join-Path $pixelFonts "fusion-pixel-${px}px-proportional-zh_hans.ttf.woff2") -Destination $fontsDir -Force
}
Copy-Item -LiteralPath (Join-Path $pixelFonts "OFL.txt") -Destination (Join-Path $fontsDir "FusionPixel-OFL.txt") -Force

if ($RimeConfigDir) {
  if (-not (Test-Path (Join-Path $RimeConfigDir "rime_ice.schema.yaml"))) {
    throw "Missing rime_ice.schema.yaml in $RimeConfigDir"
  }
  if ($DictPackDir -and (-not (Test-Path (Join-Path $DictPackDir "cn_dicts")) -or -not (Test-Path (Join-Path $DictPackDir "rime_ice.dict.yaml")))) {
    throw "Missing cn_dicts or rime_ice.dict.yaml in $DictPackDir"
  }
  # 0.1.20 shipped an old config without these keys, which disabled long-sentence AI ranking
  $customText = Get-Content -LiteralPath (Join-Path $RimeConfigDir "rime_ice.custom.yaml") -Raw -Encoding UTF8 -ErrorAction SilentlyContinue
  foreach ($key in @('translator/max_sentences', 'llm_rerank:', 'nc_min_chars', 'long_sentence_keep')) {
    if (-not $customText -or -not $customText.Contains($key)) {
      throw "rime_ice.custom.yaml from $rimeSource lacks '$key'; the Rime config is too old or not for the Suzu core"
    }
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
  foreach ($d in @("opencc", "en_dicts")) {
    $srcD = Join-Path $RimeConfigDir $d
    if (Test-Path $srcD) { Copy-Item -Path $srcD -Destination (Join-Path $shareDir $d) -Recurse -Force }
  }
  # 码表方案（五笔等）：整个目录照搬，新增方案不用改这里
  $tablesDir = Join-Path $shareDir "tables"
  New-Item -ItemType Directory -Path $tablesDir -Force | Out-Null
  Copy-Item -Path (Join-Path $repoRoot "shared\tables\*") -Include *.yaml, *.txt -Destination $tablesDir -Force
  # 英文词的中文替身（中英混输打分用），放在英文词典旁边
  $enDicts = Join-Path $shareDir "en_dicts"
  if (Test-Path -LiteralPath $enDicts) {
    Copy-Item -LiteralPath (Join-Path $repoRoot "shared\en_gloss.txt") -Destination (Join-Path $enDicts "en_gloss.txt") -Force
  }
  # 随包自带的 OpenCC 简繁转换数据（s2t.json + STCharacters/STPhrases.txt），
  # 补齐 rime-suzu/opencc 只带 emoji 词表导致 Windows 简繁切换找不到 s2t.json 的缺失
  $bundledOpencc = Join-Path $repoRoot "shared\opencc"
  if (Test-Path -LiteralPath $bundledOpencc) {
    $dstOpencc = Join-Path $shareDir "opencc"
    if (-not (Test-Path -LiteralPath $dstOpencc)) {
      New-Item -ItemType Directory -Path $dstOpencc -Force | Out-Null
    }
    Get-ChildItem -LiteralPath $bundledOpencc -File | ForEach-Object {
      $target = Join-Path $dstOpencc $_.Name
      if (-not (Test-Path -LiteralPath $target)) {
        Copy-Item -LiteralPath $_.FullName -Destination $target -Force
      }
    }
  }
  # Of the schema's lua/ directory only the lunar data is still used (the native lunar translator looks up
  # lua/lunar.db); the scripts are not shipped.
  $lunarDb = Join-Path $RimeConfigDir "lua\lunar.db"
  if (Test-Path $lunarDb) {
    New-Item -ItemType Directory -Force -Path (Join-Path $shareDir "lua") | Out-Null
    Copy-Item -Path $lunarDb -Destination (Join-Path $shareDir "lua\lunar.db") -Force
  }
  $customYaml = Join-Path $RimeConfigDir "rime_ice.custom.yaml"
  if (Test-Path $customYaml) {
    Copy-Item -Path $customYaml -Destination (Join-Path $shareDir "suzu_rime_ice.yaml") -Force
  }
  # Wire suzu_rime_ice -> suzu_pack -> rime_ice.custom -> suzu_settings -> suzu_dicts -> suzu_grammar
  # into rime_ice.schema.yaml. suzu_dicts holds translator/packs for user-imported dictionaries (written by the input core, ime-151).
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
        $outLines.Add('  - suzu_dicts:/patch?')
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
      $outLines.Add('  - suzu_dicts:/patch?')
      $outLines.Add('  - suzu_grammar:/patch?')
    }
    $outLines | Set-Content -Path $schemaPath -Encoding UTF8
  }
  # Native candidate pipeline (ime-137): replace Suzu's Lua components and the schema tools with suzu_native_*
  # placeholders, same as macos/scripts/stage_shared_data.sh. List indexes stay the same, so patches by index
  # still apply. input-core builds the tool chain (core/addons) in the placeholders' order. librime-lua is not
  # loaded, so no lua_* component may remain.
  $suzuYaml = Join-Path $shareDir "suzu_rime_ice.yaml"
  if (-not (Test-Path $suzuYaml)) { throw "The schema has no rime_ice.custom.yaml; Suzu's components cannot be wired in" }
  $utf8 = New-Object System.Text.UTF8Encoding($false)
  $files = @($schemaPath, $suzuYaml)
  $text = @{}
  foreach ($f in $files) { $text[$f] = [System.IO.File]::ReadAllText($f, $utf8) }
  $suzuSlots = [ordered]@{
    'lua_filter@\*recent_boost_filter' = 'suzu_native_slot@recent'
    'lua_processor@\*ai_rerank_processor' = 'suzu_native_processor@processor'
    'lua_processor@\*ai_rerank_app_ctx' = 'suzu_native_processor@app_ctx'
    'lua_filter@\*ai_rerank_filter' = 'suzu_native_slot@rerank'
  }
  foreach ($pat in $suzuSlots.Keys) {
    $re = "(?m)$pat(?=\r?$)"
    if ([regex]::Matches($text[$suzuYaml], $re).Count -ne 1) {
      throw "suzu_rime_ice.yaml: '$pat' must appear once to become a native placeholder"
    }
    $text[$suzuYaml] = [regex]::Replace($text[$suzuYaml], $re, $suzuSlots[$pat])
  }
  $nativeTools = @(
    'filter:corrector', 'filter:autocap_filter', 'filter:v_filter', 'filter:pin_cand_filter', 'filter:cn_en_spacer',
    'filter:model_badge_filter', 'filter:long_word_filter', 'filter:reduce_english_filter', 'filter:emoji_defer_filter',
    'filter:cold_word_drop.filter', 'filter:search@radical_pinyin',
    'translator:date_translator', 'translator:lunar', 'translator:uuid', 'translator:unicode', 'translator:number_translator',
    'translator:calc_translator', 'translator:ab_question_translator', 'translator:force_gc',
    'processor:select_character', 'processor:cold_word_drop.processor', 'processor:digit_sep_cn'
  )
  foreach ($tool in $nativeTools) {
    $kind, $name = $tool -split ':', 2
    $slot = switch ($kind) {
      'processor' { "suzu_native_processor@$name" }
      'translator' { "suzu_native_translator@$name" }
      default { "suzu_native_slot@${kind}:$name" }
    }
    $re = "lua_$kind@\*$([regex]::Escape($name))(?=\s|$)"
    $n = 0
    foreach ($f in $files) {
      $c = [regex]::Matches($text[$f], $re).Count
      if ($c -gt 0) {
        $text[$f] = [regex]::Replace($text[$f], $re, $slot)
        $n += $c
      }
    }
    if ($n -ne 1) { throw "lua_$kind@*$name appears $n times in the schema (expected 1); cannot use a native placeholder" }
  }
  foreach ($f in $files) {
    $code = [regex]::Replace($text[$f], '#.*', '')
    $left = [regex]::Matches($code, 'lua_(processor|translator|filter|segmentor)@\S+')
    if ($left.Count -gt 0) {
      throw "$(Split-Path $f -Leaf) still has Lua components without a native placeholder: $($left[0].Value)"
    }
    [System.IO.File]::WriteAllText($f, $text[$f], $utf8)
  }
  if ($DictPackDir) {
    foreach ($entry in @("cn_dicts", "cn_dicts_cell", "rime_ice.dict.yaml", "suzu_pack.yaml")) {
      $source = Join-Path $DictPackDir $entry
      if (Test-Path -LiteralPath $source) {
        Copy-Item -LiteralPath $source -Destination $shareDir -Recurse -Force
      }
    }
  } else {
    $catalog = Get-Content (Join-Path $repoRoot "dicts.json") -Raw -Encoding UTF8 | ConvertFrom-Json
    $pack = $catalog.packs | Where-Object { $_.id -eq "frost" }
    $packWork = Join-Path ([System.IO.Path]::GetTempPath()) ("suzu-frost-" + [guid]::NewGuid())
    New-Item -ItemType Directory -Path $packWork | Out-Null
    try {
      if (-not $DictPackArchive) {
        $DictPackArchive = Join-Path $packWork "frost.zip"
        Invoke-WebRequest -UseBasicParsing -Uri $pack.url -OutFile $DictPackArchive
      }
      if ((Get-FileHash -LiteralPath $DictPackArchive -Algorithm SHA256).Hash -ne $pack.sha256) {
        throw "The bundled Frost dictionary archive failed SHA-256 verification"
      }
      $unpacked = Join-Path $packWork "unpacked"
      Expand-Archive -LiteralPath $DictPackArchive -DestinationPath $unpacked
      $tables = Join-Path $unpacked "cn_dicts_frost"
      $main = Get-Content (Join-Path $tables "pack.main.yaml") -Raw -Encoding UTF8
      $main = $main -creplace '(?m)^name: suzu\r?$', 'name: rime_ice' -creplace 'cn_dicts_frost', 'cn_dicts'
      $utf8 = [System.Text.UTF8Encoding]::new($false)
      [IO.File]::WriteAllText((Join-Path $shareDir "rime_ice.dict.yaml"), $main, $utf8)
      [IO.File]::WriteAllText((Join-Path $shareDir "suzu_pack.yaml"), "patch:`n  schema/name: $($pack.schema_label)`n", $utf8)

      Copy-Item -LiteralPath $tables -Destination (Join-Path $shareDir "cn_dicts") -Recurse
      Copy-Item -LiteralPath (Join-Path $unpacked "cn_dicts_frost_cell") -Destination (Join-Path $shareDir "cn_dicts_cell") -Recurse
      Move-Item -LiteralPath (Join-Path $shareDir "cn_dicts/pack.lock") -Destination (Join-Path $shareDir "dict_pack.lock")
      Remove-Item -LiteralPath (Join-Path $shareDir "cn_dicts/pack.main.yaml")
    } finally {
      $resolvedWork = (Resolve-Path -LiteralPath $packWork).Path
      if ($resolvedWork -eq $packWork) {
        Remove-Item -LiteralPath $resolvedWork -Recurse -Force
      }
    }
  }
  [IO.File]::WriteAllText((Join-Path $shareDir "rime_config.source"), "$rimeSource`n", [System.Text.UTF8Encoding]::new($false))
  if ($rimeExport) { Remove-Item -LiteralPath $rimeExport -Recurse -Force }
  Write-Host "Staged full Rime schema ($rimeSource) with native placeholders and dictionaries into $shareDir"
}

Set-Content -Path (Join-Path $shareDir "README.txt") -Encoding utf8 `
  -Value "Suzu share directory (models.json, built-in dictionaries, schemas, and lunar data)."

Write-Host "Staged Windows client artifacts into $StageDir (VcRedist=$VcRedistDir)"
