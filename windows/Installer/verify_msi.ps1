param(
  [Parameter(Mandatory = $true)][string]$MsiPath
)

$ErrorActionPreference = "Stop"
$resolved = (Resolve-Path $MsiPath).ProviderPath

$installer = New-Object -ComObject WindowsInstaller.Installer
$db = $installer.GetType().InvokeMember("OpenDatabase", "InvokeMethod", $null, $installer, @($resolved, 0))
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
$entries | Where-Object { $_.Name -match "^(Suzu|README)" } | Format-Table -AutoSize

$checks = @(
  @{ Name = "SuzuServer.exe"; Dir = "INSTALLFOLDER" },
  @{ Name = "SuzuControl.dll"; Dir = "INSTALLFOLDER" },
  @{ Name = "SuzuTIP.dll"; Dir = "X64TIPFOLDER" },
  @{ Name = "SuzuTIP.dll"; Dir = "X86TIPFOLDER" },
  @{ Name = "SuzuSettings.exe"; Dir = "SETTINGSFOLDER" },
  @{ Name = "README.txt"; Dir = "SHAREFOLDER" }
)

foreach ($chk in $checks) {
  $hit = $entries | Where-Object { $_.Name -eq $chk.Name -and $_.Dir -eq $chk.Dir }
  if (-not $hit) {
    throw "Missing expected MSI file entry: $($chk.Dir)\$($chk.Name)"
  }
}

Write-Host "MSI verification passed (read-only table check, no install executed): $resolved"
