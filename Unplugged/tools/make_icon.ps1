param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path)
# The program's icon, drawn fresh: a guitar badge (IconDraw) on a rounded gold
# tile, written as assets\unplugged.ico (PNG images at 256, 128, 64, 48, 32
# and 16) and assets\unplugged_256.png.
Add-Type -AssemblyName System.Drawing, PresentationCore, WindowsBase
Add-Type -Path (Join-Path $PSScriptRoot 'IconDraw.cs') -ReferencedAssemblies PresentationCore, WindowsBase, System.Xaml, System.Core
$assets = Join-Path $Root 'assets'
$badge = Join-Path $env:TEMP 'unplugged_icon_badge.png'
[IconDraw]::Angle = -22; [IconDraw]::Mirror = $true
[IconDraw]::InstrumentBadge($badge, 64, 'guitar', 4)

function Tile([int]$size) {
    $b = New-Object Drawing.Bitmap $size, $size
    $g = [Drawing.Graphics]::FromImage($b)
    $g.SmoothingMode = 'AntiAlias'; $g.InterpolationMode = 'HighQualityBicubic'
    $r = $size * 0.2; $inset = [math]::Max(0.5, $size * 0.02)
    $path = New-Object Drawing.Drawing2D.GraphicsPath
    $w = $size - 2 * $inset
    $path.AddArc($inset, $inset, 2 * $r, 2 * $r, 180, 90); $path.AddArc($inset + $w - 2 * $r, $inset, 2 * $r, 2 * $r, 270, 90)
    $path.AddArc($inset + $w - 2 * $r, $inset + $w - 2 * $r, 2 * $r, 2 * $r, 0, 90); $path.AddArc($inset, $inset + $w - 2 * $r, 2 * $r, 2 * $r, 90, 90)
    $path.CloseFigure()
    $fill = New-Object Drawing.Drawing2D.LinearGradientBrush ([Drawing.PointF]::new(0, 0)), ([Drawing.PointF]::new(0, $size)), ([Drawing.Color]::FromArgb(255, 252, 206, 64)), ([Drawing.Color]::FromArgb(255, 176, 92, 16))
    $g.FillPath($fill, $path)
    $g.DrawPath((New-Object Drawing.Pen ([Drawing.Color]::FromArgb(255, 40, 22, 6)), ([math]::Max(1, $size * 0.03))), $path)
    $img = [Drawing.Image]::FromFile($badge)
    $m = $size * 0.12
    $g.DrawImage($img, [single]$m, [single]$m, [single]($size - 2 * $m), [single]($size - 2 * $m)); $img.Dispose()
    $g.Dispose()
    $ms = New-Object IO.MemoryStream; $b.Save($ms, [Drawing.Imaging.ImageFormat]::Png)
    if ($size -eq 256) { $b.Save((Join-Path $assets 'unplugged_256.png'), [Drawing.Imaging.ImageFormat]::Png) }
    $b.Dispose(); return ,$ms.ToArray()
}

$sizes = 256, 128, 64, 48, 32, 16
$images = foreach ($s in $sizes) { ,(Tile $s) }
$out = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter $out
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]; $data = $images[$i]
    $w.Write([byte]($s % 256)); $w.Write([byte]($s % 256)); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([uint16]1); $w.Write([uint16]32); $w.Write([uint32]$data.Length); $w.Write([uint32]$offset)
    $offset += $data.Length
}
foreach ($data in $images) { $w.Write($data) }
$w.Flush(); [IO.File]::WriteAllBytes((Join-Path $assets 'unplugged.ico'), $out.ToArray())
"icon: $($sizes -join ', ')"
