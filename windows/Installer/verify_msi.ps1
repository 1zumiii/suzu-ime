param(
  [Parameter(Mandatory = $true)][string]$MsiPath,
  [switch]$RequireCoreDlls
)

$ErrorActionPreference = "Stop"
$resolved = (Resolve-Path $MsiPath).ProviderPath

$installer = New-Object -ComObject WindowsInstaller.Installer
$db = $installer.GetType().InvokeMember("OpenDatabase", "InvokeMethod", $null, $installer, @($resolved, 0))

# 1. Verify File table
$view = $db.GetType().InvokeMember("OpenView", "InvokeMethod", $null, $db, @("SELECT File.File, File.FileName, Component.Directory_ FROM File, Component WHERE File.Component_ = Component.Component"))
$view.GetType().InvokeMember("Execute", "InvokeMethod", $null, $view, $null)

$entries = @()
while ($true) {
  $rec = $view.GetType().InvokeMember("Fetch", "InvokeMethod", $null, $view, $null)
  if ($null -eq $rec) { break }
  $id  = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(1))
  $raw = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(2))
  $dir = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(3))
  $name = if ($raw -match "\|(.+)$") { $Matches[1] } else { $raw }
  $entries += [pscustomobject]@{ Id = $id; Name = $name; Dir = $dir }
}
$view.GetType().InvokeMember("Close", "InvokeMethod", $null, $view, $null)

Write-Host "MSI File table entries ($($entries.Count) total):"
$entries | Where-Object { $_.Name -match "^(Suzu|rime|vcruntime|msvcp|coreclr|models\.json|README)" } | Format-Table -AutoSize

$checks = @(
  @{ Name = "SuzuServer.exe"; Dir = "INSTALLFOLDER" },
  @{ Name = "SuzuControl.dll"; Dir = "INSTALLFOLDER" },
  @{ Name = "vcruntime140.dll"; Dir = "INSTALLFOLDER" },
  @{ Name = "msvcp140.dll"; Dir = "INSTALLFOLDER" },
  @{ Name = "SuzuTIP.dll"; Dir = "X64TIPPAYLOAD" },
  @{ Name = "SuzuTIP.dll"; Dir = "X86TIPPAYLOAD" },
  @{ Name = "SuzuSettings.exe"; Dir = "SETTINGSFOLDER" },
  @{ Name = "coreclr.dll"; Dir = "SETTINGSFOLDER" },
  @{ Name = "models.json"; Dir = "SHAREFOLDER" }
)
if ($RequireCoreDlls) {
  $checks += @{ Name = "rime_llm.dll"; Dir = "INSTALLFOLDER" }
  $checks += @{ Name = "rime.dll"; Dir = "INSTALLFOLDER" }
}

foreach ($chk in $checks) {
  $hit = $entries | Where-Object { $_.Name -eq $chk.Name -and $_.Dir -eq $chk.Dir }
  if (-not $hit) {
    throw "Missing expected MSI file entry: $($chk.Dir)\$($chk.Name)"
  }
}

# 2. Verify CustomAction table: SuzuServer.exe copies the TIP payload to tip\<arch> and registers it
#    (and moves the pre-0.1.26 TIP aside), rolls that back on failure, and unregisters it on uninstall.
$caView = $db.GetType().InvokeMember("OpenView", "InvokeMethod", $null, $db, @("SELECT Action, Source, Target FROM CustomAction"))
$caView.GetType().InvokeMember("Execute", "InvokeMethod", $null, $caView, $null)

$caEntries = @()
while ($true) {
  $rec = $caView.GetType().InvokeMember("Fetch", "InvokeMethod", $null, $caView, $null)
  if ($null -eq $rec) { break }
  $caEntries += [pscustomobject]@{
    Action = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(1))
    Source = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(2))
    Target = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(3))
  }
}
$caView.GetType().InvokeMember("Close", "InvokeMethod", $null, $caView, $null)

Write-Host "MSI CustomAction entries ($($caEntries.Count) total):"
$caEntries | Format-Table -AutoSize

foreach ($req in @(@("InstallTip", "--install-tip"), @("RollbackTip", "--rollback-tip"), @("UninstallTip", "--uninstall-tip"))) {
  $hit = $caEntries | Where-Object { $_.Action -eq $req[0] -and $_.Source -eq "FileSuzuServer" -and $_.Target -match "^$($req[1]) " }
  if (-not $hit) {
    throw "Missing expected TSF registration CustomAction: $($req[0])"
  }
}
# The old product must be removed after the new files and InstallTip run (afterInstallExecute),
# so its InstallValidate no longer finds the loaded TIP. RemoveExistingProducts must follow InstallExecute.
$seqView = $db.GetType().InvokeMember("OpenView", "InvokeMethod", $null, $db, @("SELECT Action, Sequence FROM InstallExecuteSequence"))
$seqView.GetType().InvokeMember("Execute", "InvokeMethod", $null, $seqView, $null)
$seq = @{}
while ($true) {
  $rec = $seqView.GetType().InvokeMember("Fetch", "InvokeMethod", $null, $seqView, $null)
  if ($null -eq $rec) { break }
  $seq[$rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(1))] = [int]$rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(2))
}
$seqView.GetType().InvokeMember("Close", "InvokeMethod", $null, $seqView, $null)
if (-not ($seq["RemoveExistingProducts"] -gt $seq["InstallExecute"] -and $seq["InstallTip"] -lt $seq["InstallExecute"] -and $seq["RollbackTip"] -lt $seq["InstallTip"])) {
  throw "Bad sequence: RemoveExistingProducts=$($seq['RemoveExistingProducts']) InstallExecute=$($seq['InstallExecute']) InstallTip=$($seq['InstallTip']) RollbackTip=$($seq['RollbackTip'])"
}
# Install adds Suzu to the current user's input method list; uninstall removes it.
foreach ($req in @(@("EnableImeForUser", "--enable-ime"), @("DisableImeForUser", "--disable-ime"))) {
  $hit = $caEntries | Where-Object { $_.Action -eq $req[0] -and $_.Target -match "SuzuServer.*$($req[1])" }
  if (-not $hit) {
    throw "Missing expected input method list CustomAction: $($req[0])"
  }
}

# 3. Ensure no Registry table entry alters default IME or Preload.
$hasRegTable = $db.GetType().InvokeMember("TablePersistent", "GetProperty", $null, $db, @("Registry"))
if ($hasRegTable -eq 1) {
  $regView = $db.GetType().InvokeMember("OpenView", "InvokeMethod", $null, $db, @('SELECT Root, `Key`, Name, Value FROM Registry'))
  $regView.GetType().InvokeMember("Execute", "InvokeMethod", $null, $regView, $null)
  while ($true) {
    $rec = $regView.GetType().InvokeMember("Fetch", "InvokeMethod", $null, $regView, $null)
    if ($null -eq $rec) { break }
    $k = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(2))
    $n = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(3))
    $v = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(4))
    if ($k -match "Keyboard Layout\\Preload|Substitutes|Control Panel\\International|DefaultInputMethod" -or
        ($n -eq "Enable" -and $v -ne "#0")) {
      throw "Forbidden registry entry detected: $k $n=$v"
    }
  }
  $regView.GetType().InvokeMember("Close", "InvokeMethod", $null, $regView, $null)
}

Write-Host "MSI verification passed (read-only File + CustomAction + Registry check, no install executed): $resolved"
