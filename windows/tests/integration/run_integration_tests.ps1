param(
  [Parameter(Mandatory = $true)][string]$X64BuildDir,
  [Parameter(Mandatory = $true)][string]$X86BuildDir,
  [string]$SettingsExe = "",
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
$pipe1 = "\\.\pipe\Suzu.Test.$tag.A"
$pipe2 = "\\.\pipe\Suzu.Test.$tag.B"
$mutex1 = "Local\SuzuTestMutex.$tag.A"
$mutex2 = "Local\SuzuTestMutex.$tag.B"
$dataDir = Join-Path $WorkDir "data"

function Start-TestServer {
  param(
    [string]$PipeName,
    [string]$MutexName,
    [string]$DataDir,
    [string]$ReadyEventName,
    [string]$StopEventName,
    [string]$LogFile
  )
  $readyEv = New-Object System.Threading.EventWaitHandle($false, [System.Threading.EventResetMode]::ManualReset, $ReadyEventName)
  $stopEv  = New-Object System.Threading.EventWaitHandle($false, [System.Threading.EventResetMode]::ManualReset, $StopEventName)
  $proc = Start-Process -FilePath $serverExe -ArgumentList @(
    "--pipe-name", $PipeName,
    "--mutex-name", $MutexName,
    "--data-dir", $DataDir,
    "--ready-event", $ReadyEventName,
    "--stop-event", $StopEventName
  ) -PassThru -NoNewWindow -RedirectStandardError $LogFile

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
  param($Handle)
  $Handle.Stop.Set() | Out-Null
  if (-not $Handle.Proc.WaitForExit(5000)) {
    $Handle.Proc.Kill()
    throw "SuzuServer did not exit cleanly within 5s"
  }
  $Handle.Ready.Dispose()
  $Handle.Stop.Dispose()
}

$srv1 = $null
$srv2 = $null
$srv3 = $null

try {
  Write-Host "1. Starting primary SuzuServer (writer)..."
  $srv1 = Start-TestServer -PipeName $pipe1 -MutexName $mutex1 -DataDir $dataDir `
    -ReadyEventName "Local\SuzuReady.$tag.1" -StopEventName "Local\SuzuStop.$tag.1" `
    -LogFile (Join-Path $WorkDir "srv1.log")

  $log1 = Get-Content $srv1.Log -Raw
  if ($log1 -notmatch "role=writer") { throw "Primary server did not acquire writer lock:`n$log1" }

  Write-Host "2. Verifying duplicate launch with same mutex exits immediately..."
  $dupLog = Join-Path $WorkDir "dup.log"
  $dup = Start-Process -FilePath $serverExe -ArgumentList @(
    "--pipe-name", $pipe1, "--mutex-name", $mutex1, "--data-dir", $dataDir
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

  Write-Host "3. Running x64 and x86 IPC integration suites against primary server..."
  & $clientX64 $pipe1
  if ($LASTEXITCODE -ne 0) { throw "x64 IPC client failed with $LASTEXITCODE" }
  & $clientX86 $pipe1
  if ($LASTEXITCODE -ne 0) { throw "x86 IPC client failed with $LASTEXITCODE" }

  $inst1 = (& $clientX64 $pipe1 --print-instance).Trim()
  if (-not $inst1) { throw "Failed to query primary server instance ID" }

  if ($SettingsExe -and (Test-Path $SettingsExe)) {
    Write-Host "4. Running SuzuSettings -> SuzuControl P/Invoke control handshake..."
    & $SettingsExe --probe-control $pipe1
    if ($LASTEXITCODE -ne 0) { throw "SuzuSettings control probe failed with $LASTEXITCODE" }
  }

  Write-Host "5. Starting second-session server on same dataDir (must enter readonly mode)..."
  $srv2 = Start-TestServer -PipeName $pipe2 -MutexName $mutex2 -DataDir $dataDir `
    -ReadyEventName "Local\SuzuReady.$tag.2" -StopEventName "Local\SuzuStop.$tag.2" `
    -LogFile (Join-Path $WorkDir "srv2.log")
  $log2 = Get-Content $srv2.Log -Raw
  if ($log2 -notmatch "role=readonly") { throw "Second server should be readonly:`n$log2" }

  Write-Host "6. Stopping primary server and verifying writer-lock handoff + new instance ID..."
  Stop-TestServer $srv1
  $srv1 = $null

  $srv3 = Start-TestServer -PipeName $pipe1 -MutexName $mutex1 -DataDir $dataDir `
    -ReadyEventName "Local\SuzuReady.$tag.3" -StopEventName "Local\SuzuStop.$tag.3" `
    -LogFile (Join-Path $WorkDir "srv3.log")
  $log3 = Get-Content $srv3.Log -Raw
  if ($log3 -notmatch "role=writer") { throw "Restarted server did not reacquire writer lock:`n$log3" }

  $inst3 = (& $clientX64 $pipe1 --print-instance).Trim()
  if (-not $inst3 -or $inst3 -eq $inst1) {
    throw "Expected new server_instance_id after restart (old=$inst1, new=$inst3)"
  }

  Stop-TestServer $srv2; $srv2 = $null
  Stop-TestServer $srv3; $srv3 = $null

  Write-Host "ALL WINDOWS CROSS-PROCESS INTEGRATION TESTS PASSED (old=$inst1 -> new=$inst3)"
} finally {
  foreach ($h in @($srv1, $srv2, $srv3)) {
    if ($null -ne $h) {
      try { Stop-TestServer $h } catch { try { $h.Proc.Kill() } catch {} }
    }
  }
}
