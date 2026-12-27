param([int]$N, [int]$From = 0, [int]$To = 999, [string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path)
# A large view of some of an atlas's glyph boxes: each glyph at 6x with its
# number, size and its top and bottom in the atlas, for reading by eye.
Add-Type -AssemblyName System.Drawing
$cat = Import-Csv (Join-Path $Root 'texture_sort\categories.csv')
$key = ($cat | Where-Object { [int]$_.N -eq $N }).Key
$src = [Drawing.Bitmap]::FromFile((Join-Path $Root "texture_dump\$key.png"))
$boxes = @(Import-Csv (Join-Path $Root "texture_sort\fonts\atlas$N.csv")) | Where-Object { [int]$_.I -ge $From -and [int]$_.I -le $To }
$cell = 110; $cols = 12; $z = 6
$sheet = New-Object Drawing.Bitmap -ArgumentList ($cols * $cell), ([math]::Ceiling(@($boxes).Count / $cols) * $cell)
$g = [Drawing.Graphics]::FromImage($sheet); $g.Clear([Drawing.Color]::FromArgb(30, 30, 40))
$g.InterpolationMode = 'NearestNeighbor'; $g.PixelOffsetMode = 'Half'
$f = New-Object Drawing.Font -ArgumentList 'Arial', 9, ([Drawing.FontStyle]::Bold)
$k = 0
foreach ($b in $boxes) {
    $x = ($k % $cols) * $cell; $y = [math]::Floor($k / $cols) * $cell
    $w = [int]$b.W; $h = [int]$b.H
    $s = [math]::Min($z, [math]::Min(($cell - 8) / $w, ($cell - 30) / $h))
    $g.DrawImage($src, (New-Object Drawing.Rectangle -ArgumentList ($x + 4), ($y + 16), ([int]($w * $s)), ([int]($h * $s))), (New-Object Drawing.Rectangle -ArgumentList ([int]$b.X), ([int]$b.Y), $w, $h), [Drawing.GraphicsUnit]::Pixel)
    $g.DrawString("#$($b.I)  ${w}x$h", $f, [Drawing.Brushes]::Yellow, $x + 2, $y + 1)
    $k++
}
$g.Dispose()
$out = Join-Path $Root "texture_sort\fonts\zoom${N}_$From-$To.png"
$sheet.Save($out, [Drawing.Imaging.ImageFormat]::Png); $sheet.Dispose(); $src.Dispose()
$out
