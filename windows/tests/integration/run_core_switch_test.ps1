# 换内核测试（core_switch_test.cpp）：起一个测试服务，跑切换、排队写入、换不上的内核等用例，再量外壳转发的耗时。
# 要求本机装着 Suzu（由系统来激活外壳），没装时跳过，返回 0。管道、互斥量和数据目录都是测试专用的，不影响正在使用的 Suzu。x86 传 32 位的 TipBuildDir。
param(
  [Parameter(Mandatory = $true)][string]$TipBuildDir,
  [Parameter(Mandatory = $true)][string]$ServerExe,
  [Parameter(Mandatory = $true)][string]$ShareDir,
  [Parameter(Mandatory = $true)][string]$CoreDir,
  [Parameter(Mandatory = $true)][string]$WorkDir
)
$ErrorActionPreference = "Stop"
$tag = [guid]::NewGuid().ToString('N').Substring(0, 8)
$work = Join-Path $WorkDir "switch-$tag"
New-Item -ItemType Directory -Force $work | Out-Null
$bin = Join-Path $TipBuildDir "tests\integration"
$srv = $null
try {
  $ready = New-Object System.Threading.EventWaitHandle($false, 'ManualReset', "Local\SuzuReady.$tag.W")
  $stop = New-Object System.Threading.EventWaitHandle($false, 'ManualReset', "Local\SuzuStop.$tag.W")
  $srv = Start-Process $ServerExe -PassThru -RedirectStandardError "$work\srv.log" -ArgumentList @(
    "--pipe-name", "\\.\pipe\Suzu.Test.$tag.Sw", "--control-pipe-name", "\\.\pipe\Suzu.Test.$tag.SwCtl",
    "--mutex-name", "Local\SuzuTestMutex.$tag.Sw", "--data-dir", "`"$work\data`"",
    "--ready-event", "Local\SuzuReady.$tag.W", "--stop-event", "Local\SuzuStop.$tag.W",
    "--shared-data-dir", "`"$ShareDir`"", "--core-dir", "`"$CoreDir`"")
  $null = $srv.Handle
  if (-not $ready.WaitOne(20000)) { throw "测试服务未就绪，见 $work\srv.log" }
  $exe = Join-Path $bin "win_core_switch_test.exe"
  & $exe run $work (Join-Path $TipBuildDir "SuzuTIP\SuzuTIP.dll") (Join-Path $TipBuildDir "SuzuTIP\SuzuTipCore.dll") $bin `
    "\\.\pipe\Suzu.Test.$tag.Sw"
  $rc = $LASTEXITCODE
  if ($rc -eq 77) { exit 0 }
  $cost = Join-Path $work "cost"
  New-Item -ItemType Directory -Force $cost | Out-Null
  Copy-Item (Join-Path $TipBuildDir "SuzuTIP\SuzuTIP.dll") $cost
  Copy-Item (Join-Path $bin "fake_core_noop.dll") (Join-Path $cost "SuzuTipCore-000000000001.dll")
  [IO.File]::WriteAllText("$cost\current.txt", "current=SuzuTipCore-000000000001.dll`r`nhot_switch=1`r`n")
  & $exe cost $cost
  if ($rc -eq 0) { $rc = $LASTEXITCODE }
} finally {
  if ($srv -and -not $srv.HasExited) { $stop.Set() | Out-Null; if (-not $srv.WaitForExit(3000)) { $srv.Kill() } }
}
exit $rc
