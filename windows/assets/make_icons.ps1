# 生成 Suzu Windows 图标（应用图标与托盘图标）。
# 样式：深色圆角方块，黄色“文”字，右下一道黄色弧线。
# 每个尺寸单独绘制（不从大图缩小），16 px 下笔画也清楚。
# 用法：pwsh -File windows/assets/make_icons.ps1
param(
  [string]$OutDir = $PSScriptRoot
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

$variants = @{
  # 默认：应用图标、托盘图标。
  "suzu"          = @{ Bg = "#2B2B30"; Border = "#46464D"; Glyph = "#F7C433"; Swoosh = "#F7C433" }
  # 禁用：服务未就绪或输入法关闭时托盘用。
  "suzu_disabled" = @{ Bg = "#6B6B70"; Border = "#808086"; Glyph = "#C9C9CC"; Swoosh = "#C9C9CC" }
}
$sizes = 16, 20, 24, 32, 40, 48, 64, 256

function New-RoundedRect([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
  $p = New-Object System.Drawing.Drawing2D.GraphicsPath
  $d = 2 * $r
  $p.AddArc($x, $y, $d, $d, 180, 90)
  $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
  $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
  $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
  $p.CloseFigure()
  return $p
}

function Render-Icon([int]$size, $colors) {
  $bmp = New-Object System.Drawing.Bitmap $size, $size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
  $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
  $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
  $g.Clear([System.Drawing.Color]::Transparent)

  $s = [float]$size
  # 小尺寸留更少的边，图形更饱满。
  $inset = if ($size -le 20) { 0.0 } else { $s * 0.04 }
  $radius = $s * 0.22
  $bg = New-RoundedRect $inset $inset ($s - 2 * $inset) ($s - 2 * $inset) $radius
  $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.ColorTranslator]::FromHtml($colors.Bg))), $bg)
  # 细描边：深色任务栏上也能看出方块轮廓。
  if ($size -ge 24) {
    $pen = New-Object System.Drawing.Pen ([System.Drawing.ColorTranslator]::FromHtml($colors.Border)), ([Math]::Max(1.0, $s / 64))
    $g.DrawPath($pen, $bg)
  }

  # “文”字：略偏左上，给右下的弧线留位置。
  $fontPx = $s * 0.58
  $font = New-Object System.Drawing.Font("Microsoft YaHei UI", $fontPx, [System.Drawing.FontStyle]::Bold, [System.Drawing.GraphicsUnit]::Pixel)
  $glyphBrush = New-Object System.Drawing.SolidBrush ([System.Drawing.ColorTranslator]::FromHtml($colors.Glyph))
  $fmt = New-Object System.Drawing.StringFormat
  $fmt.Alignment = [System.Drawing.StringAlignment]::Center
  $fmt.LineAlignment = [System.Drawing.StringAlignment]::Center
  $path = New-Object System.Drawing.Drawing2D.GraphicsPath
  $path.AddString("文", $font.FontFamily, [int][System.Drawing.FontStyle]::Bold, $fontPx, (New-Object System.Drawing.RectangleF 0, 0, $s, $s), $fmt)
  # 按实际字形外框居中，再整体上移一点。
  $b = $path.GetBounds()
  $m = New-Object System.Drawing.Drawing2D.Matrix
  $m.Translate(($s - $b.Width) / 2 - $b.X - $s * 0.01, ($s - $b.Height) / 2 - $b.Y - $s * 0.09)
  $path.Transform($m)
  $g.FillPath($glyphBrush, $path)

  # 右下弧线：两条贝塞尔曲线围成的月牙，左细右粗。
  $sw = New-Object System.Drawing.Drawing2D.GraphicsPath
  # 上沿是一条平缓的弧，下沿比上沿低，右端最厚，像毛笔收笔。
  $th = [Math]::Max($s * 0.09, 2.0)
  $sw.AddBezier($s * 0.24, $s * 0.86, $s * 0.44, $s * 0.90, $s * 0.70, $s * 0.86, $s * 0.86, $s * 0.68)
  $sw.AddBezier($s * 0.86, $s * 0.68, $s * 0.78, $s * 0.86 + $th, $s * 0.46, $s * 0.92 + $th * 0.5, $s * 0.24, $s * 0.86)
  $sw.CloseFigure()
  $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.ColorTranslator]::FromHtml($colors.Swoosh))), $sw)

  $g.Dispose()
  return $bmp
}

function Write-Ico([string]$path, $pngs) {
  $fs = [System.IO.File]::Create($path)
  $w = New-Object System.IO.BinaryWriter $fs
  $w.Write([UInt16]0); $w.Write([UInt16]1); $w.Write([UInt16]$pngs.Count)
  $offset = 6 + 16 * $pngs.Count
  foreach ($e in $pngs) {
    $dim = if ($e.Size -ge 256) { 0 } else { $e.Size }
    $w.Write([byte]$dim); $w.Write([byte]$dim); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([UInt16]1); $w.Write([UInt16]32)
    $w.Write([UInt32]$e.Bytes.Length); $w.Write([UInt32]$offset)
    $offset += $e.Bytes.Length
  }
  foreach ($e in $pngs) { $w.Write($e.Bytes) }
  $w.Dispose()
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
foreach ($name in $variants.Keys) {
  $entries = @()
  foreach ($size in $sizes) {
    $bmp = Render-Icon $size $variants[$name]
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    if ($size -eq 256) { $bmp.Save((Join-Path $OutDir "$name.png"), [System.Drawing.Imaging.ImageFormat]::Png) }
    $bmp.Dispose()
    $entries += @{ Size = $size; Bytes = $ms.ToArray() }
  }
  Write-Ico (Join-Path $OutDir "$name.ico") $entries
  Write-Host "wrote $name.ico ($($sizes -join ', '))"
}
