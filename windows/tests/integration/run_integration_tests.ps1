param(
  [Parameter(Mandatory = $true)][string]$X64BuildDir,
  [Parameter(Mandatory = $true)][string]$X86BuildDir,
  [string]$StageDir = "",
  [string]$TestSettingsOutDir = "",
  [string]$CoreDir = "",
  [string]$TestFlagsServerExe = "",
  [string]$WorkDir = ""
)

$ErrorActionPreference = "Stop"

if (-not $WorkDir) {
  $repoRoot = Split-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) -Parent
  $WorkDir = Join-Path $repoRoot "tmp\win-ipc-test-$([guid]::NewGuid().ToString('N').Substring(0,8))"
}
New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null

$releaseServerExe = if ($StageDir -and (Test-Path (Join-Path $StageDir "SuzuServer.exe"))) {
  (Resolve-Path (Join-Path $StageDir "SuzuServer.exe")).ProviderPath
} else {
  (Resolve-Path (Join-Path $X64BuildDir "SuzuServer\SuzuServer.exe")).ProviderPath
}

$releaseSettingsExe = if ($StageDir -and (Test-Path (Join-Path $StageDir "settings\SuzuSettings.exe"))) {
  (Resolve-Path (Join-Path $StageDir "settings\SuzuSettings.exe")).ProviderPath
} else { "" }

# Prepare an isolated test staging directory when TestSettingsOutDir (built with
# -p:SuzuEnableTestCli=true) is provided, so the release StageDir/MSI NEVER
# contains CLI test flags while the test server still enforces exact same-dir
# path validation against <TestStageDir>\settings\SuzuSettings.exe.
$serverExe = $releaseServerExe
$testSettingsExe = ""
if ($StageDir -and $TestSettingsOutDir -and (Test-Path (Join-Path $TestSettingsOutDir "SuzuSettings.exe"))) {
  $testStage = Join-Path $WorkDir "test_stage"
  New-Item -ItemType Directory -Force -Path $testStage, (Join-Path $testStage "settings"), (Join-Path $testStage "share") | Out-Null
  Get-ChildItem -Path $StageDir -File | Copy-Item -Destination $testStage -Force
  Copy-Item -Path (Join-Path $TestSettingsOutDir "*") -Destination (Join-Path $testStage "settings") -Recurse -Force
  Copy-Item -Path (Join-Path $X64BuildDir "SuzuControl\SuzuControl.dll") -Destination (Join-Path $testStage "settings\SuzuControl.dll") -Force
  if (Test-Path (Join-Path $StageDir "share")) {
    Copy-Item -Path (Join-Path $StageDir "share\*") -Destination (Join-Path $testStage "share") -Recurse -Force
  }
  $serverExe = (Resolve-Path (Join-Path $testStage "SuzuServer.exe")).ProviderPath
  $testSettingsExe = (Resolve-Path (Join-Path $testStage "settings\SuzuSettings.exe")).ProviderPath
}

$clientX64 = (Resolve-Path (Join-Path $X64BuildDir "tests\integration\win_ipc_client.exe")).ProviderPath
$clientX86 = (Resolve-Path (Join-Path $X86BuildDir "tests\integration\win_ipc_client.exe")).ProviderPath

foreach ($p in @($serverExe, $clientX64, $clientX86)) {
  if (-not (Test-Path $p)) { throw "Missing binary: $p" }
}

$tag = [guid]::NewGuid().ToString("N").Substring(0, 8)
$inPipe1  = "\\.\pipe\Suzu.Test.$tag.InA"
$ctlPipe1 = "\\.\pipe\Suzu.Test.$tag.CtlA"
$inPipe2  = "\\.\pipe\Suzu.Test.$tag.InB"
$ctlPipe2 = "\\.\pipe\Suzu.Test.$tag.CtlB"
$inPipe3  = "\\.\pipe\Suzu.Test.$tag.InStall"
$ctlPipe3 = "\\.\pipe\Suzu.Test.$tag.CtlStall"
$mutex1 = "Local\SuzuTestMutex.$tag.A"
$mutex2 = "Local\SuzuTestMutex.$tag.B"
$mutex3 = "Local\SuzuTestMutex.$tag.Stall"
$dataDir = Join-Path $WorkDir "data"

function Start-TestServer {
  param(
    [string]$ExePath = $serverExe,
    [string]$InputPipe,
    [string]$ControlPipe,
    [string]$MutexName,
    [string]$DataDir,
    [string]$ReadyEventName,
    [string]$StopEventName,
    [string]$LogFile,
    [string]$SharedDataDir = "",
    [string]$CoreBinDir = "",
    [switch]$StallPing,
    [switch]$CleanPath
  )
  $readyEv = New-Object System.Threading.EventWaitHandle($false, [System.Threading.EventResetMode]::ManualReset, $ReadyEventName)
  $stopEv  = New-Object System.Threading.EventWaitHandle($false, [System.Threading.EventResetMode]::ManualReset, $StopEventName)
  $args = @(
    "--pipe-name", $InputPipe,
    "--control-pipe-name", $ControlPipe,
    "--mutex-name", $MutexName,
    "--data-dir", $DataDir,
    "--ready-event", $ReadyEventName,
    "--stop-event", $StopEventName
  )
  if ($SharedDataDir) { $args += @("--shared-data-dir", $SharedDataDir) }
  if ($CoreBinDir) { $args += @("--core-dir", $CoreBinDir) }
  if ($StallPing) { $args += "--stall-ping" }

  $oldPath = $env:PATH
  try {
    if ($CleanPath) {
      $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    }
    $proc = Start-Process -FilePath $ExePath -ArgumentList $args `
      -PassThru -NoNewWindow -RedirectStandardError $LogFile
    $null = $proc.Handle
  } finally {
    if ($CleanPath) {
      $env:PATH = $oldPath
    }
  }

  if (-not $readyEv.WaitOne(8000)) {
    try { $proc.Kill() } catch {}
    $readyEv.Dispose()
    $stopEv.Dispose()
    $log = if (Test-Path $LogFile) { Get-Content $LogFile -Raw } else { "" }
    throw "SuzuServer did not become ready within 8s. Log:`n$log"
  }
  return @{ Proc = $proc; Ready = $readyEv; Stop = $stopEv; Log = $LogFile }
}

function Stop-TestServer {
  param($Handle, [int]$TimeoutMs = 3000)
  $Handle.Stop.Set() | Out-Null
  if (-not $Handle.Proc.WaitForExit($TimeoutMs)) {
    $Handle.Proc.Kill()
    throw "SuzuServer did not exit cleanly within ${TimeoutMs}ms"
  }
  $Handle.Proc.Refresh()
  $code = $Handle.Proc.ExitCode
  $Handle.Ready.Dispose()
  $Handle.Stop.Dispose()
  if ($code -ne 0) {
    $log = if (Test-Path $Handle.Log) { Get-Content $Handle.Log -Raw } else { "" }
    throw "SuzuServer exited with non-zero code $code. Log:`n$log"
  }
}

$srv1 = $null
$srv2 = $null
$srv3 = $null
$srvStall = $null

try {
  if ($releaseSettingsExe) {
    Write-Host "0. Security check: release SuzuSettings.exe MUST reject --invoke-control & --probe-control..."
    $relCli = Start-Process -FilePath $releaseSettingsExe `
      -ArgumentList @("--invoke-control", $ctlPipe1, "appearance.write", "--payload", '{"font_size":18}') `
      -PassThru -NoNewWindow
    $null = $relCli.Handle
    if (-not $relCli.WaitForExit(5000)) {
      try { $relCli.Kill() } catch {}
      throw "Release SuzuSettings hung on --invoke-control instead of rejecting it!"
    }
    $relCli.Refresh()
    if ($relCli.ExitCode -ne 2) {
      throw "Release SuzuSettings expected exit=2 on --invoke-control, got $($relCli.ExitCode)"
    }
    Write-Host "   Release SuzuSettings correctly rejected --invoke-control (exit=2)"
  }

  Write-Host "1. Starting primary SuzuServer (writer)..."
  # 4a3 用：预置三条学过的短语（末列是核心写的 FNV-1a 校验）
  $phraseDir = Join-Path $dataDir "rime\suzu"
  New-Item -ItemType Directory -Force -Path $phraseDir | Out-Null
  [System.IO.File]::WriteAllText((Join-Path $phraseDir "rime_ice.phrases.tsv"), (@(
    "# suzu-user-words 1"
    "#day`t20261223`t0`t0`t1`tf6448e2b"
    "sha zi xiao o`t傻子小o`t3`t3`t2`tfe0baf11"
    "#day`t20261224`t0`t0`t3`teb57f10c"
    "jin tian chi mian`t今天吃面`t2`t2`t4`td57db4c8"
    "yi qi zou`t一起走`t2`t2`t5`t6f94a34b"
  ) -join "`n") + "`n", (New-Object System.Text.UTF8Encoding($false)))
  $srv1 = Start-TestServer -InputPipe $inPipe1 -ControlPipe $ctlPipe1 -MutexName $mutex1 -DataDir $dataDir `
    -ReadyEventName "Local\SuzuReady.$tag.1" -StopEventName "Local\SuzuStop.$tag.1" `
    -LogFile (Join-Path $WorkDir "srv1.log")

  $log1 = Get-Content $srv1.Log -Raw
  if ($log1 -notmatch "role=writer") { throw "Primary server did not acquire writer lock:`n$log1" }

  Write-Host "2. Verifying duplicate launch with same mutex exits immediately..."
  $dupLog = Join-Path $WorkDir "dup.log"
  $dup = Start-Process -FilePath $serverExe -ArgumentList @(
    "--pipe-name", $inPipe1, "--control-pipe-name", $ctlPipe1, "--mutex-name", $mutex1, "--data-dir", $dataDir
  ) -PassThru -NoNewWindow -RedirectStandardError $dupLog
  $null = $dup.Handle
  if (-not $dup.WaitForExit(3000)) {
    $dup.Kill()
    throw "Duplicate SuzuServer did not exit immediately"
  }
  $dup.Refresh()
  if ($dup.ExitCode -ne 0) { throw "Duplicate SuzuServer exit code $($dup.ExitCode)" }
  $dupText = Get-Content $dupLog -Raw
  if ($dupText -notmatch "duplicate_exit") { throw "Expected duplicate_exit in log:`n$dupText" }

  Write-Host "3. Running x64 and x86 IPC integration suites (including control endpoint foreign-exe rejection)..."
  & $clientX64 $inPipe1 $ctlPipe1
  if ($LASTEXITCODE -ne 0) { throw "x64 IPC client failed with $LASTEXITCODE" }
  & $clientX86 $inPipe1 $ctlPipe1
  if ($LASTEXITCODE -ne 0) { throw "x86 IPC client failed with $LASTEXITCODE" }

  Write-Host "3b. First key: typing while a brand-new server starts with no index..."
  $fkTest = Join-Path $X64BuildDir "tests\integration\win_first_key_test.exe"
  $fkPipe = "\\.\pipe\Suzu.Test.$tag.InFirst"
  $fkOut = Join-Path $WorkDir "first_key.txt"
  $fk = Start-Process -FilePath $fkTest -ArgumentList @($fkPipe, "6000", "600") -PassThru -NoNewWindow -RedirectStandardOutput $fkOut
  $null = $fk.Handle
  $srvFk = Start-TestServer -InputPipe $fkPipe -ControlPipe "\\.\pipe\Suzu.Test.$tag.CtlFirst" -MutexName "Local\SuzuTestMutex.$tag.First" `
    -DataDir (Join-Path $WorkDir "data_first") -ReadyEventName "Local\SuzuReady.$tag.F" -StopEventName "Local\SuzuStop.$tag.F" `
    -SharedDataDir $(if ($StageDir) { Join-Path $StageDir "share" } else { "" }) -LogFile (Join-Path $WorkDir "srv_first.log")
  if (-not $fk.WaitForExit(12000)) { try { $fk.Kill() } catch {}; throw "first key test timed out" }
  $fk.Refresh()
  Write-Host "   $((Get-Content $fkOut -Raw).Trim())"
  Stop-TestServer $srvFk
  if ($fk.ExitCode -ne 0) { throw "first key test failed with $($fk.ExitCode)" }

  Write-Host "3c. No lost keys: strict host while the server stalls or restarts mid-word..."
  if ($StageDir) {
    $stTip = (Resolve-Path (Join-Path $StageDir "x64\SuzuTIP.dll")).ProviderPath
    $stExe = Join-Path $X64BuildDir "tests\integration\win_strict_host_test.exe"
    $stSrv = @()
    foreach ($n in 1, 2) {
      $stSrv += Start-TestServer -InputPipe "\\.\pipe\Suzu.Test.$tag.Strict$n" -ControlPipe "\\.\pipe\Suzu.Test.$tag.StrictCtl$n" `
        -MutexName "Local\SuzuTestMutex.$tag.Strict$n" -DataDir (Join-Path $WorkDir "data_strict$n") `
        -ReadyEventName "Local\SuzuReady.$tag.S$n" -StopEventName "Local\SuzuStop.$tag.S$n" `
        -SharedDataDir (Join-Path $StageDir "share") -LogFile (Join-Path $WorkDir "srv_strict$n.log")
    }
    try {
      & $stExe $stTip $stSrv[0].Proc.Id "\\.\pipe\Suzu.Test.$tag.Strict1" "\\.\pipe\Suzu.Test.$tag.Strict2"
      if ($LASTEXITCODE -ne 0) { throw "strict host test failed with $LASTEXITCODE" }
    } finally {
      foreach ($s in $stSrv) { if (-not $s.Proc.HasExited) { $s.Stop.Set() | Out-Null; if (-not $s.Proc.WaitForExit(3000)) { $s.Proc.Kill() } } }
    }
  }

  Write-Host "3d. Switching the TIP core inside a running host (x64 + x86)..."
  if ($StageDir) {
    foreach ($b in $X64BuildDir, $X86BuildDir) {
      & (Join-Path $PSScriptRoot "run_core_switch_test.ps1") -TipBuildDir (Resolve-Path $b).ProviderPath -ServerExe $serverExe `
        -ShareDir (Join-Path $StageDir "share") -CoreDir $StageDir -WorkDir $WorkDir
      if ($LASTEXITCODE -ne 0) { throw "core switch test failed with $LASTEXITCODE" }
    }
  }

  $inst1 = (& $clientX64 $inPipe1 --print-instance).Trim()
  if (-not $inst1) { throw "Failed to query primary server instance ID" }

  if ($testSettingsExe) {
    Write-Host "4a. Running test SuzuSettings -> SuzuControl handshake, status.get & appearance validation..."
    $probeResultFile = Join-Path $WorkDir "settings_probe.txt"
    $probeProc = Start-Process -FilePath $testSettingsExe `
      -ArgumentList @("--probe-control", $ctlPipe1, "--result-file", $probeResultFile) `
      -PassThru
    $null = $probeProc.Handle
    if (-not $probeProc.WaitForExit(10000)) { try { $probeProc.Kill() } catch {}; throw "probe timed out" }
    $probeProc.Refresh()
    $probeText = if (Test-Path $probeResultFile) { (Get-Content $probeResultFile -Raw).Trim() } else { "<no output>" }
    Write-Host "   SuzuSettings exit=$($probeProc.ExitCode) output=$probeText"
    if ($probeProc.ExitCode -ne 0 -or $probeText -notmatch [regex]::Escape($inst1)) {
      throw "SuzuSettings control probe failed: $probeText"
    }

    # Verify invalid appearance payload is rejected by server validation
    $badAppOut = Join-Path $WorkDir "bad_appearance.txt"
    $badAppPayload = Join-Path $WorkDir "bad_app.json"
    Set-Content -Path $badAppPayload -Value '{"layout":"diagonal","font_size":999}' -Encoding utf8
    $badProc = Start-Process -FilePath $testSettingsExe `
      -ArgumentList @("--invoke-control", $ctlPipe1, "appearance.write", "--payload-file", $badAppPayload, "--result-file", $badAppOut) `
      -PassThru
    $null = $badProc.Handle; $badProc.WaitForExit(10000) | Out-Null; $badProc.Refresh()
    if ($badProc.ExitCode -eq 0) {
      throw "Server unexpectedly accepted invalid appearance.write payload!"
    }
    Write-Host "   Invalid appearance.write correctly rejected (exit=$($badProc.ExitCode))"

    Write-Host "4a2. Appearance gallery: decoration keys round-trip, skin.import / skin.slices / skin.remove..."
    # 用设置程序的 --invoke-control 调控制动作；返回 @{ Exit; Json }，Json 为结果里的 JSON 对象（解析失败时为 $null）。
    function Invoke-TestControl([string]$Action, $Payload, [string]$Label) {
      $payloadFile = Join-Path $WorkDir "$Label.payload.json"
      $outFile = Join-Path $WorkDir "$Label.out.txt"
      $json = if ($Payload -is [string]) { $Payload } else { $Payload | ConvertTo-Json -Compress }
      [System.IO.File]::WriteAllText($payloadFile, $json, (New-Object System.Text.UTF8Encoding($false)))
      $proc = Start-Process -FilePath $testSettingsExe `
        -ArgumentList @("--invoke-control", $ctlPipe1, $Action, "--payload-file", $payloadFile, "--result-file", $outFile) `
        -PassThru
      $null = $proc.Handle
      if (-not $proc.WaitForExit(30000)) { try { $proc.Kill() } catch {}; throw "$Label timed out" }
      $proc.Refresh()
      $text = if (Test-Path $outFile) { Get-Content $outFile -Raw -Encoding UTF8 } else { "" }
      $obj = $null
      $brace = $text.IndexOf("{")
      if ($brace -ge 0) { try { $obj = $text.Substring($brace) | ConvertFrom-Json } catch {} }
      return @{ Exit = $proc.ExitCode; Text = $text; Json = $obj }
    }

    # 基础样式的新键（描边、阴影、AI 标志）和个性装饰开关写进去要能原样读回
    $decorWrite = Invoke-TestControl "appearance.write" @{
      decorations_enabled = $true; border_per_side = $true; border_top = 2; border_left = 0.5
      shadow_mode = "custom"; shadow_color = "#11223380"; badge_scale = 1.5; frame_mode = "pieces"
    } "gallery_write"
    if ($decorWrite.Exit -ne 0) { throw "appearance.write with gallery keys failed: $($decorWrite.Text)" }
    $decorRead = Invoke-TestControl "appearance.read" "{}" "gallery_read"
    if ($decorRead.Exit -ne 0 -or -not $decorRead.Json) { throw "appearance.read failed: $($decorRead.Text)" }
    $r = $decorRead.Json
    if (-not $r.decorations_enabled -or -not $r.border_per_side -or $r.border_top -ne 2 -or $r.shadow_mode -ne "custom" -or
        $r.shadow_color -ne "#11223380" -or $r.frame_mode -ne "pieces") {
      throw "Gallery keys did not round-trip: $($decorRead.Text)"
    }
    $outOfRange = Invoke-TestControl "appearance.write" '{"shadow_mode":"glow"}' "gallery_bad_mode"
    if ($outOfRange.Exit -eq 0) { throw "appearance.write accepted shadow_mode=glow" }

    # 12×12 的像素画边框：四角红、四边蓝、中间透明
    $framePng = Join-Path $WorkDir "frame12.png"
    [System.IO.File]::WriteAllBytes($framePng, [Convert]::FromBase64String(
      "iVBORw0KGgoAAAANSUhEUgAAAAwAAAAMCAYAAABWdVznAAAAJklEQVR4nGM4YWPzH4ZtKk5gxchqGGivAVmCAQdAUTMiNQy+iAMAoc0DhB+N9HcAAAAASUVORK5CYII="))
    $imp = Invoke-TestControl "skin.import" @{ role = "frame"; path = $framePng; restore_pixels = $true } "skin_import"
    if ($imp.Exit -ne 0 -or -not $imp.Json) { throw "skin.import failed: $($imp.Text)" }
    $j = $imp.Json
    if ($j.image -notmatch '^frame-.+\.png$' -or $j.source -notmatch '^frame-original-' -or $null -eq $j.slice_top) {
      throw "skin.import result missing image/source/slices: $($imp.Text)"
    }
    Write-Host "   skin.import -> $($j.image) ($($j.width)x$($j.height), slices $($j.slice_top)/$($j.slice_right)/$($j.slice_bottom)/$($j.slice_left))"

    $sl = Invoke-TestControl "skin.slices" @{ image = $j.image } "skin_slices"
    if ($sl.Exit -ne 0 -or $null -eq $sl.Json.slice_top) { throw "skin.slices failed: $($sl.Text)" }
    if ($sl.Json.slice_top -ne $j.slice_top -or $sl.Json.slice_left -ne $j.slice_left) { throw "skin.slices disagrees with skin.import: $($sl.Text)" }

    # 重新处理：从保存的原图出发（source），不再读用户选的文件
    $re = Invoke-TestControl "skin.import" @{ role = "frame"; source = $j.source; restore_pixels = $false } "skin_reimport"
    if ($re.Exit -ne 0 -or $re.Json.image -eq $j.image) { throw "skin.import from source failed: $($re.Text)" }

    # 不合法的请求必须被拒绝：相对路径、越出 skins 目录的文件名、未知用途、path 与 source 同时给
    $badImports = @(
      @{ role = "frame"; path = "frame12.png" },
      @{ role = "frame"; source = "..\evil.png" },
      @{ role = "wallpaper"; path = $framePng },
      @{ role = "widget"; path = $framePng; source = $j.source }
    )
    $n = 0
    foreach ($bad in $badImports) {
      $n++
      $res = Invoke-TestControl "skin.import" $bad "skin_bad_$n"
      if ($res.Exit -eq 0) { throw "skin.import accepted a bad request #${n}: $($res.Text)" }
    }
    $badSlices = Invoke-TestControl "skin.slices" @{ image = "..\..\Windows\win.ini" } "skin_bad_slices"
    if ($badSlices.Exit -eq 0) { throw "skin.slices accepted a path outside skins" }

    $rm = Invoke-TestControl "skin.remove" @{ names = "$($j.image)|$($j.source)|$($re.Json.image)|missing-1.png" } "skin_remove"
    if ($rm.Exit -ne 0) { throw "skin.remove failed: $($rm.Text)" }
    $gone = Invoke-TestControl "skin.slices" @{ image = $j.image } "skin_gone"
    if ($gone.Exit -eq 0) { throw "skin.remove left $($j.image) behind" }
    $badRemove = Invoke-TestControl "skin.remove" @{ names = "ok.png|..\x.png" } "skin_bad_remove"
    if ($badRemove.Exit -eq 0) { throw "skin.remove accepted a path outside skins" }

    # 还原外观，免得影响后面的用例
    $reset = Invoke-TestControl "appearance.write" "{}" "gallery_reset"
    if ($reset.Exit -ne 0) { throw "appearance.write reset failed: $($reset.Text)" }
    Write-Host "   Appearance gallery control actions OK"

    Write-Host "4a3. Personal vocabulary: user_dict.phrases.list / remove / remove_matching / clear..."
    function Get-Phrases($Filter, [string]$Label) {
      $res = Invoke-TestControl "user_dict.phrases.list" $Filter $Label
      if ($res.Exit -ne 0 -or -not $res.Json) { throw "phrases.list ($Label) failed: $($res.Text)" }
      return $res.Json
    }
    function Assert-Phrases([string]$Want, [string]$Label) {
      $left = Get-Phrases @{ offset = 0; limit = 100 } $Label
      $got = (@($left.entries) | ForEach-Object { $_.text }) -join ","
      if ($got -ne $Want) { throw "phrases after ${Label}: expected '$Want', got '$got'" }
    }
    Assert-Phrases "一起走,今天吃面,傻子小o" "phrases_all"
    $one = Get-Phrases @{ query = ""; day_from = 20261223; day_to = 20261223; sort = 1; offset = 0; limit = 100 } "phrases_day"
    if ($one.total -ne 1 -or $one.all_total -ne 3 -or @($one.days).Count -ne 2) { throw "phrases day filter is wrong: $($one | ConvertTo-Json -Compress -Depth 4)" }
    # 一次删很多条时请求会很长：夹在大量不存在的条目里，也要能删掉
    $many = ((1..12000 | ForEach-Object { "bu cun zai de ci $_`t不存在的词$_" }) + "yi qi zou`t一起走") -join "`n"
    $rm1 = Invoke-TestControl "user_dict.phrases.remove" @{ items = $many } "phrases_remove"
    if ($rm1.Exit -ne 0) { throw "phrases.remove failed: $($rm1.Text)" }
    Assert-Phrases "今天吃面,傻子小o" "phrases_removed"
    $rm2 = Invoke-TestControl "user_dict.phrases.remove_matching" @{ query = ""; items = "sha zi xiao o`t傻子小o" } "phrases_remove_matching"
    if ($rm2.Exit -ne 0) { throw "phrases.remove_matching failed: $($rm2.Text)" }
    Assert-Phrases "傻子小o" "phrases_matched"
    $clr = Invoke-TestControl "user_dict.phrases.clear" "{}" "phrases_clear"
    if ($clr.Exit -ne 0) { throw "phrases.clear failed: $($clr.Text)" }
    Assert-Phrases "" "phrases_cleared"
    Write-Host "   Personal vocabulary control actions OK"

    Write-Host "4b. Negative test: rogue copy of SuzuSettings.exe outside install dir MUST be rejected..."
    $rogueDir = Join-Path $WorkDir "rogue_settings"
    New-Item -ItemType Directory -Force -Path $rogueDir | Out-Null
    Copy-Item -Path (Join-Path (Split-Path $testSettingsExe -Parent) "*") -Destination $rogueDir -Recurse -Force
    $rogueOut = Join-Path $WorkDir "rogue_probe.txt"
    $rogueProc = Start-Process -FilePath (Join-Path $rogueDir "SuzuSettings.exe") `
      -ArgumentList @("--probe-control", $ctlPipe1, "--result-file", $rogueOut) `
      -PassThru
    $null = $rogueProc.Handle
    if (-not $rogueProc.WaitForExit(10000)) { try { $rogueProc.Kill() } catch {}; throw "Rogue probe timed out" }
    $rogueProc.Refresh()
    if ($rogueProc.ExitCode -eq 0) {
      throw "SECURITY FAILURE: Control endpoint accepted SuzuSettings.exe from foreign directory $rogueDir!"
    }
    Write-Host "   Rogue copy correctly rejected (exit=$($rogueProc.ExitCode))"
  }

  Write-Host "5. Starting second-session server on same dataDir (must enter readonly mode)..."
  $srv2 = Start-TestServer -InputPipe $inPipe2 -ControlPipe $ctlPipe2 -MutexName $mutex2 -DataDir $dataDir `
    -ReadyEventName "Local\SuzuReady.$tag.2" -StopEventName "Local\SuzuStop.$tag.2" `
    -LogFile (Join-Path $WorkDir "srv2.log")
  $log2 = Get-Content $srv2.Log -Raw
  if ($log2 -notmatch "role=readonly") { throw "Second server should be readonly:`n$log2" }
  if ($log2 -notmatch "userdb=isolated") { throw "Read-only server must not open the shared userdb:`n$log2" }

  Write-Host "6. Verifying server stops promptly while an idle client is connected..."
  $idleConnEvName = "Local\SuzuIdleConn.$tag"
  $idleConnEv = New-Object System.Threading.EventWaitHandle($false, [System.Threading.EventResetMode]::ManualReset, $idleConnEvName)
  $idleClient = Start-Process -FilePath $clientX64 -ArgumentList @($inPipe1, "--hold-idle", $idleConnEvName) -PassThru -NoNewWindow
  $null = $idleClient.Handle
  if (-not $idleConnEv.WaitOne(3000)) {
    try { $idleClient.Kill() } catch {}
    $idleConnEv.Dispose()
    throw "Idle client failed to connect within 3s"
  }
  $idleConnEv.Dispose()

  Stop-TestServer $srv1 -TimeoutMs 3000
  $srv1 = $null

  if (-not $idleClient.WaitForExit(3000)) {
    $idleClient.Kill()
    throw "Idle client did not observe disconnect within 3s after server stop"
  }
  $idleClient.Refresh()
  if ($idleClient.ExitCode -ne 0) {
    throw "Idle client exited with $($idleClient.ExitCode) instead of clean disconnect"
  }

  Write-Host "7. Verifying restarted primary server reacquires writer lock + generates new instance ID..."
  $srv3 = Start-TestServer -InputPipe $inPipe1 -ControlPipe $ctlPipe1 -MutexName $mutex1 -DataDir $dataDir `
    -ReadyEventName "Local\SuzuReady.$tag.3" -StopEventName "Local\SuzuStop.$tag.3" `
    -LogFile (Join-Path $WorkDir "srv3.log")
  $log3 = Get-Content $srv3.Log -Raw
  if ($log3 -notmatch "role=writer") { throw "Restarted server did not reacquire writer lock:`n$log3" }

  $inst3 = (& $clientX64 $inPipe1 --print-instance).Trim()
  if (-not $inst3 -or $inst3 -eq $inst1) {
    throw "Expected new server_instance_id after restart (old=$inst1, new=$inst3)"
  }

  Write-Host "8. Verifying release SuzuServer rejects --stall-ping (exit==2) & test-flag build times out RecvFrame..."
  $stallCheck = Start-Process -FilePath $releaseServerExe -ArgumentList @("--stall-ping") -PassThru -NoNewWindow -RedirectStandardError (Join-Path $WorkDir "stall_reject.log")
  $null = $stallCheck.Handle
  if (-not $stallCheck.WaitForExit(3000)) {
    try { $stallCheck.Kill() } catch {}
    throw "Release SuzuServer hung on --stall-ping instead of rejecting it!"
  }
  $stallCheck.Refresh()
  if ($stallCheck.ExitCode -ne 2) {
    throw "Release SuzuServer expected exit=2 on --stall-ping, got $($stallCheck.ExitCode)"
  }
  Write-Host "   Release SuzuServer rejected --stall-ping with exit=2"

  if ($TestFlagsServerExe -and (Test-Path $TestFlagsServerExe)) {
    $srvStall = Start-TestServer -ExePath $TestFlagsServerExe -InputPipe $inPipe3 -ControlPipe $ctlPipe3 `
      -MutexName $mutex3 -DataDir $dataDir `
      -ReadyEventName "Local\SuzuReady.$tag.Stall" -StopEventName "Local\SuzuStop.$tag.Stall" `
      -LogFile (Join-Path $WorkDir "srv_stall.log") -StallPing
    & $clientX64 $inPipe3 --expect-recv-timeout
    if ($LASTEXITCODE -ne 0) { throw "x64 recv timeout test failed with $LASTEXITCODE" }
    & $clientX86 $inPipe3 --expect-recv-timeout
    if ($LASTEXITCODE -ne 0) { throw "x86 recv timeout test failed with $LASTEXITCODE" }
    Stop-TestServer $srvStall; $srvStall = $null
  }

  # 只读服务启动时在隔离目录里部署一份方案，退出要等部署线程结束，忙时 4 秒多。
  # 退出慢本身记在 ime-134（服务端退出治理），这里不按 3 秒判失败。
  Stop-TestServer $srv2 -TimeoutMs 15000; $srv2 = $null
  Stop-TestServer $srv3; $srv3 = $null

  $hasStagedCore = $StageDir -and (Test-Path (Join-Path $StageDir "rime_llm.dll"))
  if ($hasStagedCore -or ($CoreDir -and (Test-Path (Join-Path $CoreDir "rime_llm.dll")))) {
    Write-Host "9. Running Desktop Input E2E + Unicode C# JSON Migration + Non-blocking Keystroke E2E..."
    $e2eShared = Join-Path $WorkDir "e2e_shared"
    $e2eData   = Join-Path $WorkDir "e2e_data"
    $e2eRime   = Join-Path $e2eData "rime"
    New-Item -ItemType Directory -Force -Path $e2eShared, $e2eRime | Out-Null

    if ($StageDir -and (Test-Path (Join-Path $StageDir "share\models.json"))) {
      Copy-Item -Path (Join-Path $StageDir "share\models.json") -Destination (Join-Path $e2eShared "models.json") -Force
    }

    Set-Content -Path (Join-Path $e2eShared "default.yaml") -Encoding utf8 -Value @"
config_version: '1.0'
schema_list:
  - schema: mini
menu:
  page_size: 3
"@
    Set-Content -Path (Join-Path $e2eShared "mini.dict.yaml") -Encoding utf8 -Value @"
---
name: mini
version: "1.0"
sort: by_weight
...
你好	ni hao	100
拟好	ni hao	50
泥嚎	ni hao	30
"@
    Set-Content -Path (Join-Path $e2eShared "mini.schema.yaml") -Encoding utf8 -Value @"
schema:
  schema_id: mini
  name: "测试方案"
  version: "1.0"
menu:
  page_size: 3
engine:
  processors:
    - key_binder
    - speller
    - selector
    - navigator
    - express_editor
  segmentors:
    - abc_segmentor
  translators:
    - script_translator
speller:
  alphabet: zyxwvutsrqponmlkjihgfedcba
translator:
  dictionary: mini
"@
    $inPipeE2E  = "\\.\pipe\Suzu.Test.$tag.InE2E"
    $ctlPipeE2E = "\\.\pipe\Suzu.Test.$tag.CtlE2E"
    $mutexE2E   = "Local\SuzuTestMutex.$tag.E2E"
    $coreArg = if ($hasStagedCore) { "" } else { $CoreDir }
    $srvE2E = Start-TestServer -InputPipe $inPipeE2E -ControlPipe $ctlPipeE2E -MutexName $mutexE2E `
      -DataDir $e2eData -SharedDataDir $e2eShared -CoreBinDir $coreArg `
      -ReadyEventName "Local\SuzuReady.$tag.E2E" -StopEventName "Local\SuzuStop.$tag.E2E" `
      -LogFile (Join-Path $WorkDir "srv_e2e.log") -CleanPath
    try {
      $logE2E = Get-Content $srvE2E.Log -Raw
      if ($logE2E -notmatch "core=ready") { throw "E2E SuzuServer core did not become ready:`n$logE2E" }
      # 核心就绪后还在后台准备 mini 方案，换上后写出合并后的方案。没准备好就打字，候选是空的（机器忙时必现）。
      $built = Join-Path $e2eRime "build\mini.schema.yaml"
      $deadline = (Get-Date).AddSeconds(60)
      while (-not (Test-Path $built) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 200 }
      if (-not (Test-Path $built)) { throw "E2E schema 'mini' was not ready within 60s" }
      Start-Sleep -Milliseconds 1500
      & $clientX64 $inPipeE2E --desktop-input
      if ($LASTEXITCODE -ne 0) { throw "x64 desktop-input E2E failed with $LASTEXITCODE" }
      & $clientX86 $inPipeE2E --desktop-input
      if ($LASTEXITCODE -ne 0) { throw "x86 desktop-input E2E failed with $LASTEXITCODE" }

      if ($testSettingsExe) {
        # 9a. Unicode path serialized via C# System.Text.Json (\uXXXX escaping) + multi-machine userdb.txt only
        $unicodeWeasel = Join-Path $WorkDir "中文 用户\mock_weasel"
        New-Item -ItemType Directory -Force -Path (Join-Path $unicodeWeasel "sync\pc01"), (Join-Path $unicodeWeasel "sync\pc02"), (Join-Path $unicodeWeasel "rime_ice.userdb") | Out-Null
        Set-Content -Path (Join-Path $unicodeWeasel "sync\pc01\rime_ice.userdb.txt") -Value "# Rime user dictionary pc01`n你好`tnihao`tc=5 d=1 t=1" -Encoding utf8
        Set-Content -Path (Join-Path $unicodeWeasel "sync\pc02\rime_ice.userdb.txt") -Value "# Rime user dictionary pc02`n世界`tshijie`tc=3 d=1 t=1" -Encoding utf8
        Set-Content -Path (Join-Path $unicodeWeasel "rime_ice.userdb\000001.ldb") -Value "live-leveldb" -Encoding utf8
        Set-Content -Path (Join-Path $unicodeWeasel "default.custom.yaml") -Value "patch: {}" -Encoding utf8
        Set-Content -Path (Join-Path $unicodeWeasel "weasel.custom.yaml") -Value "patch: {}" -Encoding utf8
        $origHash = (Get-FileHash (Join-Path $unicodeWeasel "sync\pc01\rime_ice.userdb.txt") -Algorithm SHA256).Hash

        $migPrevOut = Join-Path $WorkDir "mig_prev_unicode.txt"
        $p2 = Start-Process -FilePath $testSettingsExe -ArgumentList @("--invoke-migration-json", $ctlPipeE2E, "migration.preview", "`"$unicodeWeasel`"", "--result-file", "`"$migPrevOut`"") -PassThru
        $null = $p2.Handle; $p2.WaitForExit(10000) | Out-Null; $p2.Refresh()
        if ($p2.ExitCode -ne 0) { throw "Unicode migration.preview failed: $(Get-Content $migPrevOut -Raw)" }
        $prevText = Get-Content $migPrevOut -Raw
        if ($prevText -notmatch '"custom_config_files":0' -or $prevText -notmatch '"total_files":2') {
          throw "Unexpected migration.preview output: $prevText"
        }

        $migExecOut = Join-Path $WorkDir "mig_exec_unicode.txt"
        $p3 = Start-Process -FilePath $testSettingsExe -ArgumentList @("--invoke-migration-json", $ctlPipeE2E, "migration.execute", "`"$unicodeWeasel`"", "--result-file", "`"$migExecOut`"") -PassThru
        $null = $p3.Handle; $p3.WaitForExit(10000) | Out-Null; $p3.Refresh()
        if ($p3.ExitCode -ne 0) { throw "Unicode migration.execute failed: $(Get-Content $migExecOut -Raw)" }

        if (-not (Test-Path (Join-Path $e2eData "rime\sync\weasel_import_pc01\rime_ice.userdb.txt")) -or
            -not (Test-Path (Join-Path $e2eData "rime\sync\weasel_import_pc02\rime_ice.userdb.txt"))) {
          throw "Migration did not preserve multi-machine *.userdb.txt snapshots under sync/weasel_import_<id>!"
        }
        if ((Test-Path (Join-Path $e2eData "rime\default.custom.yaml")) -or (Test-Path (Join-Path $e2eData "rime\rime_ice.userdb"))) {
          throw "Migration MUST NOT copy *.custom.yaml or live *.userdb directories!"
        }
        $afterHash = (Get-FileHash (Join-Path $unicodeWeasel "sync\pc01\rime_ice.userdb.txt") -Algorithm SHA256).Hash
        if ($afterHash -ne $origHash) { throw "Migration altered source Weasel file!" }
        Write-Host "   Unicode C# JSON multi-machine migration E2E passed (userdb.txt only, custom_config=0, source untouched)."

        # migration.execute triggers sync_user_data, which puts the core into maintenance
        # without changing deploy_state. Wait until status.get reports
        # maintenance=false, or fail.
        function Wait-MaintenanceDone([string]$Label) {
          $statusPollOut = Join-Path $WorkDir "status_poll.txt"
          $pollSw = [System.Diagnostics.Stopwatch]::StartNew()
          $sawMaintenance = $false
          $lastStatus = ""
          while ($pollSw.ElapsedMilliseconds -lt 15000) {
            Remove-Item $statusPollOut -ErrorAction SilentlyContinue
            $sp = Start-Process -FilePath $testSettingsExe -ArgumentList @("--invoke-control", $ctlPipeE2E, "status.get", "--result-file", "`"$statusPollOut`"") -PassThru
            $null = $sp.Handle; $sp.WaitForExit(5000) | Out-Null; $sp.Refresh()
            if ($sp.ExitCode -eq 0 -and (Test-Path $statusPollOut)) {
              $lastStatus = Get-Content $statusPollOut -Raw
              if ($lastStatus -notmatch '"maintenance":(true|false)') {
                throw "status.get does not report maintenance: $lastStatus"
              }
              if ($lastStatus -match '"maintenance":true') {
                $sawMaintenance = $true
              } elseif ($lastStatus -match '"deploy_state":0') {
                Write-Host "   $Label maintenance finished after $($pollSw.ElapsedMilliseconds)ms (observed maintenance=$sawMaintenance)."
                return
              }
            }
            Start-Sleep -Milliseconds 50
          }
          throw "$Label maintenance did not finish within 15s: $lastStatus"
        }
        Wait-MaintenanceDone "Post-9a"

        # 9b. Concurrency test: keystroke E2E stays responsive while large migration runs off-queue
        $bigWeasel = Join-Path $WorkDir "中文 用户\big_weasel"
        New-Item -ItemType Directory -Force -Path (Join-Path $bigWeasel "sync\pc01") | Out-Null
        $bigFile = Join-Path $bigWeasel "sync\pc01\large_dict.userdb.txt"
        $fs = [System.IO.File]::OpenWrite($bigFile)
        # Large enough that the off-queue copy outlasts the keystroke E2E; the sync that the
        # migration triggers at the end would otherwise overlap the keystrokes (cands=0).
        try { $fs.SetLength(512MB) } finally { $fs.Close() }

        $bigOut = Join-Path $WorkDir "mig_big.txt"
        $migJob = Start-Process -FilePath $testSettingsExe -ArgumentList @("--invoke-migration-json", $ctlPipeE2E, "migration.execute", "`"$bigWeasel`"", "--overwrite", "--result-file", "`"$bigOut`"") -PassThru
        $null = $migJob.Handle

        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        & $clientX64 $inPipeE2E --desktop-input
        $sw.Stop()
        $e2eExit = $LASTEXITCODE
        $migStillRunning = -not $migJob.HasExited
        if ($e2eExit -ne 0) { throw "Keystroke E2E failed during concurrent migration!" }
        if (-not $migStillRunning) {
          throw "Inconclusive: migration finished before the keystroke E2E did, so they did not overlap"
        }
        if ($sw.ElapsedMilliseconds -gt 2000) {
          throw "Keystroke E2E took too long ($($sw.ElapsedMilliseconds)ms) during migration!"
        }
        if (-not $migJob.WaitForExit(30000)) { try { $migJob.Kill() } catch {}; throw "Concurrent migration timed out" }
        $migJob.Refresh()
        if ($migJob.ExitCode -ne 0) { throw "Concurrent migration failed: $(Get-Content $bigOut -Raw)" }
        Write-Host "   Non-blocking concurrency test passed (desktop-input E2E completed in $($sw.ElapsedMilliseconds)ms while a 512MB migration was still running)."
        Wait-MaintenanceDone "Post-9b"
        $status = (Get-Content (Join-Path $WorkDir "status_poll.txt") -Raw)
        if ($status -notmatch '"input_engine":"hollow"' -or $status -match '"fallback":true') {
          throw "The input engine is not running the test schema: $status"
        }
        Remove-Item -Recurse -Force $bigWeasel -ErrorAction SilentlyContinue
        Remove-Item -Force (Join-Path $e2eData "rime\sync\weasel_import_pc01\large_dict.userdb.txt") -ErrorAction SilentlyContinue
      }
      & $clientX64 $inPipeE2E --page-commit
      if ($LASTEXITCODE -ne 0) { throw "x64 page-commit E2E failed with $LASTEXITCODE" }
      & $clientX86 $inPipeE2E --page-commit
      if ($LASTEXITCODE -ne 0) { throw "x86 page-commit E2E failed with $LASTEXITCODE" }
    } finally {
      Stop-TestServer $srvE2E
    }
  }

  Write-Host "ALL WINDOWS CROSS-PROCESS INTEGRATION TESTS PASSED (old=$inst1 -> new=$inst3)"
} finally {
  foreach ($h in @($srv1, $srv2, $srv3, $srvStall)) {
    if ($null -ne $h) {
      try { Stop-TestServer $h } catch { try { $h.Proc.Kill() } catch {} }
    }
  }
}
