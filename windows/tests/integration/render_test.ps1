param([Parameter(Mandatory)][string]$Server, [Parameter(Mandatory)][string[]]$Clients)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$id = 'SuzuRender' + [guid]::NewGuid().ToString('N')
$root = Join-Path ([IO.Path]::GetTempPath()) $id
$pipe = "\\.\pipe\$id"
$ready = [Threading.EventWaitHandle]::new($false, 'ManualReset', "$id.Ready")
$stop = [Threading.EventWaitHandle]::new($false, 'ManualReset', "$id.Stop")
$fallback = [Threading.EventWaitHandle]::new($false, 'ManualReset', "$id.Fallback")
$proc = $null
try {
  New-Item -ItemType Directory -Path "$root\rime\skins" -Force | Out-Null
  $bitmap = [Drawing.Bitmap]::new(256,32)
  for ($x = 0; $x -lt 256; ++$x) {
    for ($y = 0; $y -lt 32; ++$y) {
      $bitmap.SetPixel($x,$y,[Drawing.Color]::FromArgb($x,100,200))
    }
  }
  $bitmap.Save("$root\rime\skins\test.png",[Drawing.Imaging.ImageFormat]::Png)
  $bitmap.Dispose()
  function Start-RenderTestServer {
    $null = $stop.Reset()
    $null = $ready.Reset()
    $serverProcess = Start-Process -RedirectStandardError "$root\log" -FilePath $Server -WindowStyle Hidden -PassThru -ArgumentList @(
      '--pipe-name',$pipe,'--mutex-name',$id,'--no-tray','--ready-event',"$id.Ready",
      '--stop-event',"$id.Stop",'--data-dir',('"' + $root + '"'),
      '--shared-data-dir',('"' + $root + '\share"'),'--core-dir',('"' + $root + '\core"'))
    if (!$ready.WaitOne(10000)) { throw 'Isolated server startup failed' }
    return $serverProcess
  }
  $proc = Start-RenderTestServer
  foreach ($animation in 0,1) {
    $json = if ($animation) {
      '{"background_image":"test.png","background_fit":"height","background_scroll":true,"background_scroll_speed":80}'
    } else { '{"decorations_enabled":false}' }
    Set-Content -LiteralPath "$root\rime\suzu_appearance.json" -Value $json -Encoding ascii
    foreach ($client in $Clients) {
      & $client $pipe $animation
      if ($LASTEXITCODE) { throw "Render test failed ($client)" }
    }
  }
  # 场景主题：静止的不出动画帧，会动的持续出帧
  New-Item -ItemType Directory -Path "$root\rime\scenes" -Force | Out-Null
  Copy-Item -Path (Join-Path $PSScriptRoot '..\..\..\core\render\themes\*') -Include '*.json','*.glb' -Destination "$root\rime\scenes"
  foreach ($scene in @(@('paper_light',0),@('crystal',1))) {
    Set-Content -LiteralPath "$root\rime\suzu_appearance.json" -Value ('{"scene_theme":"' + $scene[0] + '"}') -Encoding ascii
    foreach ($client in $Clients) {
      & $client $pipe $scene[1]
      if ($LASTEXITCODE) { throw "Scene render test failed ($client, $($scene[0]))" }
    }
  }
  Copy-Item -LiteralPath "$root\rime\skins\test.png" -Destination "$root\rime\skins\widget.png"
  $skin = '{"widget_image":"widget.png","widget_size":44,"widget_y":0,"decorations_enabled":true}'
  Set-Content -LiteralPath "$root\rime\suzu_appearance.json" -Value $skin -Encoding ascii
  foreach ($client in $Clients) {
    & $client $pipe burst
    if ($LASTEXITCODE) { throw "Decoration lost on reopen ($client)" }
  }
  foreach ($client in $Clients) {
    $null = $fallback.Reset()
    Set-Content -LiteralPath "$root\rime\suzu_appearance.json" -Value '{"layout":"horizontal"}' -Encoding ascii
    $hostProcess = Start-Process -FilePath $client -ArgumentList $pipe,$id -PassThru -WindowStyle Hidden -RedirectStandardOutput "$root\out" -RedirectStandardError "$root\err"
    if (!$fallback.WaitOne(8000) -or !$proc.WaitForExit(8000)) {
      Get-Content "$root\err"
      throw 'Failed to observe fallback'
    }
    Set-Content -LiteralPath "$root\rime\suzu_appearance.json" -Value '{"layout":"vertical"}' -Encoding ascii
    $proc = Start-RenderTestServer
    if (!$hostProcess.WaitForExit(10000) -or $hostProcess.ExitCode) {
      Get-Content "$root\err"
      throw 'Reconnect failed'
    }
    Get-Content "$root\out"
  }
} finally {
  $fallback.Dispose()
  $null = $stop.Set()
  $ready.Dispose()
  $stop.Dispose()
  if ($proc -and !$proc.WaitForExit(8000)) { throw 'Server did not stop' }
  if ((Split-Path $root -Leaf) -eq $id -and (Test-Path -LiteralPath $root)) {
    Remove-Item -LiteralPath $root -Recurse -Force
  }
}
