param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path)
# Packs the drawings from the local texture dump for outside restoration:
# the large ones as one file each (pieces the game splits joined first), the
# small ones on two shared sheets, everything at 4x on a solid background
# (black behind light art, white behind dark). kit\layout.csv records where
# every texture sits, so restored images can be cut back into pack files.
Add-Type -AssemblyName System.Drawing
$dump = Join-Path $Root 'texture_dump'
$out = Join-Path $Root 'redraw_kit'
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
New-Item -ItemType Directory -Path $out, "$out\drawings", "$out\sheets", "$out\example" | Out-Null
$cat = Import-Csv (Join-Path $Root 'texture_sort\categories.csv')
$keyOf = @{}; foreach ($r in $cat) { $keyOf[[int]$r.N] = $r.Key }
$S = 4

# Large drawings, one file each; parts at their place in texture pixels.
$large = [ordered]@{
    '01_tiger_orange'      = @(@{ N = 393; X = 0; Y = 0 })
    '02_paisley_swirl'     = @(@{ N = 173; X = 0; Y = 0 })
    '03_ornament_corner'   = @(@{ N = 25; X = 0; Y = 0 })
    '04_eagle_tiger'       = @(@{ N = 300; X = 32; Y = 0 }, @{ N = 479; X = 0; Y = 3 }, @{ N = 139; X = 0; Y = 64 })
    '05_octopus'           = @(@{ N = 366; X = 0; Y = 0 })
    '06_paisley_tall'      = @(@{ N = 481; X = 0; Y = 0 })
    '07_tentacles_column'  = @(@{ N = 553; X = 0; Y = 0 })
    '08_vines_strip'       = @(@{ N = 124; X = 0; Y = 0 })
    '09_ink_strip'         = @(@{ N = 548; X = 0; Y = 0 }, @{ N = 107; X = 256; Y = 0 })
    '10_blue_border'       = @(@{ N = 236; X = 0; Y = 0 }, @{ N = 241; X = 128; Y = 0 })
    '11_white_wing'        = @(@{ N = 367; X = 0; Y = 0 })
    '12_gold_feathers'     = @(@{ N = 459; X = 0; Y = 0 })
    '13_gold_swirls'       = @(@{ N = 486; X = 0; Y = 0 })
    '14_gold_tiger'        = @(@{ N = 99; X = 0; Y = 0 })
    '15_grey_corner'       = @(@{ N = 212; X = 0; Y = 0 })
    '16_paisley_small'     = @(@{ N = 158; X = 0; Y = 0 })
    '17_brown_wing'        = @(@{ N = 472; X = 0; Y = 0 })
}
$taken = @{ 310 = $true; 547 = $true }  # the tiger: restored already
foreach ($parts in $large.Values) { foreach ($p in $parts) { $taken[$p.N] = $true } }

function Join-Parts($parts) {
    $imgs = foreach ($p in $parts) { [Drawing.Image]::FromFile("$dump\$($keyOf[$p.N]).png") }
    $w = 0; $h = 0
    for ($k = 0; $k -lt $parts.Count; $k++) { $w = [math]::Max($w, $parts[$k].X + $imgs[$k].Width); $h = [math]::Max($h, $parts[$k].Y + $imgs[$k].Height) }
    $b = New-Object Drawing.Bitmap -ArgumentList ([int]$w), ([int]$h)
    $g = [Drawing.Graphics]::FromImage($b); $g.CompositingMode = 'SourceCopy'
    $sizes = for ($k = 0; $k -lt $parts.Count; $k++) { $g.DrawImage($imgs[$k], $parts[$k].X, $parts[$k].Y, $imgs[$k].Width, $imgs[$k].Height); @{ W = $imgs[$k].Width; H = $imgs[$k].Height }; $imgs[$k].Dispose() }
    $g.Dispose()
    return @{ Bitmap = $b; Sizes = @($sizes) }
}
function Test-Light([Drawing.Bitmap]$b) {
    $sum = 0.0; $n = 0
    for ($y = 0; $y -lt $b.Height; $y += 2) { for ($x = 0; $x -lt $b.Width; $x += 2) {
        $c = $b.GetPixel($x, $y); if ($c.A -lt 128) { continue }; $sum += ($c.R + $c.G + $c.B) / 3.0; $n++ } }
    return $n -gt 0 -and ($sum / $n) -ge 110
}
function Draw-Up([Drawing.Graphics]$g, [Drawing.Bitmap]$b, [int]$x, [int]$y) {
    $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'
    $g.DrawImage($b, $x, $y, $b.Width * $S, $b.Height * $S)
}

$layout = New-Object System.Collections.ArrayList
foreach ($name in $large.Keys) {
    $j = Join-Parts $large[$name]; $b = $j.Bitmap
    $light = Test-Light $b
    $pad = 64
    $canvas = New-Object Drawing.Bitmap -ArgumentList ($b.Width * $S + 2 * $pad), ($b.Height * $S + 2 * $pad)
    $g = [Drawing.Graphics]::FromImage($canvas)
    $g.Clear($(if ($light) { [Drawing.Color]::Black } else { [Drawing.Color]::White }))
    Draw-Up $g $b $pad $pad; $g.Dispose()
    $file = "drawings\$name.png"
    $canvas.Save((Join-Path $out $file), [Drawing.Imaging.ImageFormat]::Png)
    for ($k = 0; $k -lt $large[$name].Count; $k++) {
        $p = $large[$name][$k]
        [void]$layout.Add([pscustomobject]@{ File = $file; Key = $keyOf[$p.N]; X = $pad + $p.X * $S; Y = $pad + $p.Y * $S; W = $j.Sizes[$k].W * $S; H = $j.Sizes[$k].H * $S
            ImageW = $canvas.Width; ImageH = $canvas.Height; Background = $(if ($light) { 'black' } else { 'white' }) })
    }
    "{0,-22} {1}x{2} -> {3}x{4} on {5}" -f $name, $b.Width, $b.Height, $canvas.Width, $canvas.Height, $(if ($light) { 'black' } else { 'white' })
    $canvas.Dispose(); $b.Dispose()
}

# Small drawings: two sheets by background, shelf-packed, 4x, wide gaps.
$small = foreach ($r in $cat | Where-Object Category -eq 'art') { if (-not $taken[[int]$r.N]) { $r } }
$items = foreach ($r in $small) { $b = [Drawing.Bitmap]::FromFile("$dump\$($r.Key).png"); @{ Key = $r.Key; Bitmap = $b; Light = (Test-Light $b) } }
foreach ($light in $true, $false) {
    $set = @($items | Where-Object { $_.Light -eq $light } | Sort-Object { $_.Bitmap.Height } -Descending)
    if ($set.Count -eq 0) { continue }
    $sheetW = 1600; $gap = 80; $x = $gap; $y = $gap; $shelf = 0; $place = @()
    foreach ($it in $set) {
        $w = $it.Bitmap.Width * $S; $h = $it.Bitmap.Height * $S
        if ($x + $w + $gap -gt $sheetW) { $x = $gap; $y += $shelf + $gap; $shelf = 0 }
        $place += @{ It = $it; X = $x; Y = $y }; $x += $w + $gap; $shelf = [math]::Max($shelf, $h)
    }
    $sheetH = $y + $shelf + $gap
    $sheet = New-Object Drawing.Bitmap -ArgumentList $sheetW, $sheetH
    $g = [Drawing.Graphics]::FromImage($sheet)
    $g.Clear($(if ($light) { [Drawing.Color]::Black } else { [Drawing.Color]::White }))
    $file = "sheets\small_$(if ($light) { 'light_on_black' } else { 'dark_on_white' }).png"
    foreach ($pl in $place) {
        Draw-Up $g $pl.It.Bitmap $pl.X $pl.Y
        [void]$layout.Add([pscustomobject]@{ File = $file; Key = $pl.It.Key; X = $pl.X; Y = $pl.Y; W = $pl.It.Bitmap.Width * $S; H = $pl.It.Bitmap.Height * $S
            ImageW = $sheetW; ImageH = $sheetH; Background = $(if ($light) { 'black' } else { 'white' }) })
    }
    $g.Dispose(); $sheet.Save((Join-Path $out $file), [Drawing.Imaging.ImageFormat]::Png); $sheet.Dispose()
    "$file : $($set.Count) drawings, ${sheetW}x$sheetH"
}
foreach ($it in $items) { $it.Bitmap.Dispose() }
$layout | Export-Csv -NoTypeInformation (Join-Path $out 'layout.csv')

# The tiger, before and after, as the reference for what came back well.
Copy-Item (Join-Path $Root 'tiger_redraw\tiger_on_black_768x1024.png') "$out\example\tiger_before_768x1024.png"
Copy-Item (Join-Path $Root 'tiger_redraw\redraw_from_user.png') "$out\example\tiger_after.png"
Copy-Item (Join-Path $PSScriptRoot 'redraw_kit_README.txt') (Join-Path $out 'README.txt')
