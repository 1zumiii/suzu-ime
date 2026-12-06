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
  @{ Name = "SuzuTIP.dll"; Dir = "X64TIPFOLDER" },
  @{ Name = "SuzuTIP.dll"; Dir = "X86TIPFOLDER" },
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

# 2. Verify Registry table: register TIP only, never auto-enable or touch default IME.
$regView = $db.GetType().InvokeMember("OpenView", "InvokeMethod", $null, $db, @('SELECT Root, `Key`, Name, Value FROM Registry'))
$regView.GetType().InvokeMember("Execute", "InvokeMethod", $null, $regView, $null)

$regEntries = @()
while ($true) {
  $rec = $regView.GetType().InvokeMember("Fetch", "InvokeMethod", $null, $regView, $null)
  if ($null -eq $rec) { break }
  $regEntries += [pscustomobject]@{
    Root  = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(1))
    Key   = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(2))
    Name  = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(3))
    Value = $rec.GetType().InvokeMember("StringData", "GetProperty", $null, $rec, @(4))
  }
}
$regView.GetType().InvokeMember("Close", "InvokeMethod", $null, $regView, $null)

Write-Host "MSI Registry table entries ($($regEntries.Count) total):"
$regEntries | Format-Table -AutoSize

$hasClsidX64 = $regEntries | Where-Object { $_.Key -match "8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D01" -and $_.Value -eq "[#FileSuzuTipX64]" }
$hasClsidX86 = $regEntries | Where-Object { $_.Key -match "8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D01" -and $_.Value -eq "[#FileSuzuTipX86]" }
$hasDisabledProfile = $regEntries | Where-Object { $_.Key -match "CTF\\TIP" -and $_.Name -eq "Enable" -and $_.Value -eq "#0" }

if (-not $hasClsidX64 -or -not $hasClsidX86) {
  throw "MSI Registry table is missing x64 or x86 SuzuTIP COM CLSID registration."
}
if (-not $hasDisabledProfile) {
  throw "MSI Registry table must register TSF LanguageProfile with Enable=0 (register only, never auto-enable)."
}

foreach ($r in $regEntries) {
  if ($r.Key -match "Keyboard Layout\\Preload|Substitutes|Control Panel\\International|DefaultInputMethod" -or
      ($r.Name -eq "Enable" -and $r.Value -ne "#0")) {
    throw "Forbidden registry entry detected (must not auto-enable TIP or alter default IME): $($r.Key) $($r.Name)=$($r.Value)"
  }
}

Write-Host "MSI verification passed (read-only File + Registry check, no install executed): $resolved"
