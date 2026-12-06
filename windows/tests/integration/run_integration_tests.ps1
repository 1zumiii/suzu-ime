param(
  [Parameter(Mandatory = $true)][string]$X64BuildDir,
  [Parameter(Mandatory = $true)][string]$X86BuildDir,
  [string]$SettingsExe = "",
  [string]$CoreDir = "",
  [string]$WorkDir = ""
)

$ErrorActionPreference = "Stop"

if (-not $WorkDir) {
  $repoRoot = Split-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) -Parent
  $WorkDir = Join-Path $repoRoot "tmp\win-ipc-test-$([guid]::NewGuid().ToString('N').Substring(0,8))"
}
New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null

$serverExe = Join-Path $X64BuildDir "SuzuServer\SuzuServer.exe"
$clientX64 = Join-Path $X64BuildDir "tests\integration\win_ipc_client.exe"
$clientX86 = Join-Path $X86BuildDir "tests\integration\win_ipc_client.exe"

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
    [string]$InputPipe,
    [string]$ControlPipe,
    [string]$MutexName,
    [string]$DataDir,
    [string]$ReadyEventName,
    [string]$StopEventName,
    [string]$LogFile,
    [string]$SharedDataDir = "",
    [string]$CoreBinDir = "",
    [switch]$StallPing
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

  $proc = Start-Process -FilePath $serverExe -ArgumentList $args `
    -PassThru -NoNewWindow -RedirectStandardError $LogFile
  $null = $proc.Handle

  if (-not $readyEv.WaitOne(5000)) {
    try { $proc.Kill() } catch {}
    $readyEv.Dispose()
    $stopEv.Dispose()
    $log = if (Test-Path $LogFile) { Get-Content $LogFile -Raw } else { "" }
    throw "SuzuServer did not become ready within 5s. Log:`n$log"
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
  Write-Host "1. Starting primary SuzuServer (writer)..."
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

  Write-Host "3. Running x64 and x86 IPC integration suites (including Input/Control channel isolation)..."
  & $clientX64 $inPipe1 $ctlPipe1
  if ($LASTEXITCODE -ne 0) { throw "x64 IPC client failed with $LASTEXITCODE" }
  & $clientX86 $inPipe1 $ctlPipe1
  if ($LASTEXITCODE -ne 0) { throw "x86 IPC client failed with $LASTEXITCODE" }

  $inst1 = (& $clientX64 $inPipe1 --print-instance).Trim()
  if (-not $inst1) { throw "Failed to query primary server instance ID" }

  if ($SettingsExe -and (Test-Path $SettingsExe)) {
    Write-Host "4. Running SuzuSettings -> SuzuControl P/Invoke control handshake on Control endpoint..."
    $probeResultFile = Join-Path $WorkDir "settings_probe.txt"
    if (Test-Path $probeResultFile) { Remove-Item -Force $probeResultFile }
    $probeProc = Start-Process -FilePath $SettingsExe `
      -ArgumentList @("--probe-control", $ctlPipe1, "--result-file", $probeResultFile) `
      -PassThru
    $null = $probeProc.Handle
    if (-not $probeProc.WaitForExit(10000)) {
      try { $probeProc.Kill() } catch {}
      throw "SuzuSettings control probe timed out after 10s (likely blocked on missing runtime dialog)"
    }
    $probeProc.Refresh()
    $probeExit = $probeProc.ExitCode
    $probeText = if (Test-Path $probeResultFile) { (Get-Content $probeResultFile -Raw).Trim() } else { "<no output>" }
    Write-Host "   SuzuSettings exit=$probeExit output=$probeText"
    if ($probeExit -ne 0) {
      throw "SuzuSettings control probe failed with exit code ${probeExit}: $probeText"
    }
    if ($probeText -notmatch "SuzuSettings control probe ok:" -or $probeText -notmatch [regex]::Escape($inst1)) {
      throw "SuzuSettings control probe output did not match expected instance ${inst1}: $probeText"
    }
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

  # Stop primary server WHILE idle client is still connected. Must exit within 3s.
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

  Write-Host "8. Verifying real client RecvFrame timeout against stalled server..."
  $srvStall = Start-TestServer -InputPipe $inPipe3 -ControlPipe $ctlPipe3 -MutexName $mutex3 -DataDir $dataDir `
    -ReadyEventName "Local\SuzuReady.$tag.Stall" -StopEventName "Local\SuzuStop.$tag.Stall" `
    -LogFile (Join-Path $WorkDir "srv_stall.log") -StallPing
  & $clientX64 $inPipe3 --expect-recv-timeout
  if ($LASTEXITCODE -ne 0) { throw "x64 recv timeout test failed with $LASTEXITCODE" }
  & $clientX86 $inPipe3 --expect-recv-timeout
  if ($LASTEXITCODE -ne 0) { throw "x86 recv timeout test failed with $LASTEXITCODE" }

  Stop-TestServer $srvStall; $srvStall = $null
  Stop-TestServer $srv2; $srv2 = $null
  Stop-TestServer $srv3; $srv3 = $null

  if ($CoreDir -and (Test-Path (Join-Path $CoreDir "rime_llm.dll"))) {
    Write-Host "9. Running Stage 3 Desktop Input E2E suite (real rime_llm.dll + lua_processor + x64/x86 clients)..."
    $e2eShared = Join-Path $WorkDir "e2e_shared"
    $e2eData   = Join-Path $WorkDir "e2e_data"
    $e2eRime   = Join-Path $e2eData "rime"
    New-Item -ItemType Directory -Force -Path $e2eShared, $e2eRime | Out-Null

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
你好	nihao	100
拟好	nihao	50
泥嚎	nihao	30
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
    - lua_processor@probe_processor
    - key_binder
    - speller
    - selector
    - navigator
    - express_editor
  segmentors:
    - abc_segmentor
  translators:
    - lua_translator@probe_translator
    - script_translator
speller:
  alphabet: zyxwvutsrqponmlkjihgfedcba
translator:
  dictionary: mini
"@
    # Real Rime lua_processor + lua_translator loading rime_llm from SuzuServer's process.
    Set-Content -Path (Join-Path $e2eRime "rime.lua") -Encoding utf8 -Value @"
local _proc_ok = false
probe_processor = {
  init = function(env)
    local ok, m = pcall(require, "rime_llm")
    _proc_ok = ok and type(m) == "table" and type(m.llm_context) == "function"
  end,
  func = function(key, env)
    return 2 -- kNoop
  end
}
function probe_translator(input, seg)
  if input == "ctxprobe" then
    local ok, m = pcall(require, "rime_llm")
    if not _proc_ok or not ok or type(m) ~= "table" then
      yield(Candidate("probe", seg.start, seg._end, "PROC_ERR", ""))
      return
    end
    local text, src = m.llm_context()
    yield(Candidate("probe", seg.start, seg._end, string.format("PROC_OK:%s:%s", tostring(src or "nil"), tostring(text or "nil")), ""))
  end
end
"@

    $inPipeE2E  = "\\.\pipe\Suzu.Test.$tag.InE2E"
    $ctlPipeE2E = "\\.\pipe\Suzu.Test.$tag.CtlE2E"
    $mutexE2E   = "Local\SuzuTestMutex.$tag.E2E"
    $srvE2E = Start-TestServer -InputPipe $inPipeE2E -ControlPipe $ctlPipeE2E -MutexName $mutexE2E `
      -DataDir $e2eData -SharedDataDir $e2eShared -CoreBinDir $CoreDir `
      -ReadyEventName "Local\SuzuReady.$tag.E2E" -StopEventName "Local\SuzuStop.$tag.E2E" `
      -LogFile (Join-Path $WorkDir "srv_e2e.log")
    try {
      $logE2E = Get-Content $srvE2E.Log -Raw
      if ($logE2E -notmatch "core=ready") { throw "E2E SuzuServer core did not become ready:`n$logE2E" }
      & $clientX64 $inPipeE2E --desktop-input
      if ($LASTEXITCODE -ne 0) { throw "x64 desktop-input E2E failed with $LASTEXITCODE" }
      & $clientX86 $inPipeE2E --desktop-input
      if ($LASTEXITCODE -ne 0) { throw "x86 desktop-input E2E failed with $LASTEXITCODE" }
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
