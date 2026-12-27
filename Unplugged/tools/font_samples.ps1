# One labelled strip per game font: the top of each font atlas, enlarged with
# hard pixels, so the typeface can be recognised or searched for.
Add-Type -AssemblyName System.Drawing
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$dir = Join-Path $root 'texture_sort\fonts'
$items = @(
    @{ File = 'font116_x2.png'; Label = 'A  Main text: menus, song names, artists (now TeX Gyre Adventor)' },
    @{ File = 'font117_x2.png'; Label = 'B  Headings: SELECT SONG, screen titles' },
    @{ File = 'font520_x5.png'; Label = 'C  Small labels' },
    @{ File = 'font561_x5.png'; Label = 'D  Slab serif' },
    @{ File = 'font351_x10.png'; Label = 'E  Score digits and symbols' }
)
$w = 1400; $strip = 230
$sheet = New-Object Drawing.Bitmap -ArgumentList $w, ($items.Count * ($strip + 40))
$g = [Drawing.Graphics]::FromImage($sheet); $g.Clear([Drawing.Color]::FromArgb(24, 24, 32))
$g.InterpolationMode = 'NearestNeighbor'; $g.PixelOffsetMode = 'Half'
$font = New-Object Drawing.Font -ArgumentList 'Segoe UI', 15, ([Drawing.FontStyle]::Bold)
for ($k = 0; $k -lt $items.Count; $k++) {
    $y = $k * ($strip + 40)
    $g.DrawString($items[$k].Label, $font, [Drawing.Brushes]::Yellow, 8, $y + 6)
    $i = [Drawing.Image]::FromFile((Join-Path $dir $items[$k].File))
    $h = [math]::Min($i.Height, [int]($strip * $i.Width / $w))
    $g.DrawImage($i, (New-Object Drawing.Rectangle -ArgumentList 0, ($y + 38), $w, ([int]($h * $w / $i.Width))), (New-Object Drawing.Rectangle -ArgumentList 0, 0, $i.Width, $h), [Drawing.GraphicsUnit]::Pixel)
    $i.Dispose()
}
$g.Dispose()
$out = Join-Path $root 'texture_sort\compare\game_fonts.png'
$sheet.Save($out, [Drawing.Imaging.ImageFormat]::Png); $sheet.Dispose(); $out
