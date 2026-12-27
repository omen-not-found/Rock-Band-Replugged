param([string]$Placements, [string]$Outline = '01_tiger_orange,04_eagle_tiger',
      [string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path)
# Applies placements from placer\index.html ("name=x,y,scale;..." in kit
# pixels: 4x texture with a 64 px margin): each cut drawing drawn there, its
# own transparency, a black outline with white holes for names in -Outline,
# cut into the game's textures in texture_redraw2\.
Add-Type -AssemblyName System.Drawing
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs'), (Join-Path $PSScriptRoot 'FitRedraw.cs') -ReferencedAssemblies System.Drawing
$out = Join-Path $Root 'texture_redraw2'
New-Item -ItemType Directory -Force $out | Out-Null
$layout = Import-Csv (Join-Path $Root 'redraw_kit\layout.csv')
foreach ($pl in $Placements -split ';' | ForEach-Object { $_.Trim() } | Where-Object { $_ }) {
    $name, $v = $pl -split '='; $x, $y, $s = $v -split ',' | ForEach-Object { [double]$_ }
    $rows = @($layout | Where-Object { $_.File -eq "drawings\$name.png" })
    $W = [int]$rows[0].ImageW - 128; $H = [int]$rows[0].ImageH - 128
    $cut = [Drawing.Bitmap]::FromFile((Join-Path $Root "redraw_cut\$name.png"))
    $bg = $cut.GetPixel(0, 0)
    $c = New-Object Drawing.Bitmap -ArgumentList $W, $H
    $g = [Drawing.Graphics]::FromImage($c); $g.Clear($bg); $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'
    $g.DrawImage($cut, [single]($x - 64), [single]($y - 64), [single]($cut.Width * $s), [single]($cut.Height * $s)); $g.Dispose()
    $px = [ImageOps]::Pixels($c); $c.Dispose()
    [FitRedraw]::CutBackground($px, $W, $H, $bg.ToArgb(), 120)
    # Per drawing: black outline width, hole colour, dark edge width, drop
    # light flecks outside the body.
    $white = [int]0xFFF4F1EA -bor 0; $black = [int]0xFF080808 -bor 0
    switch ($name) {
        '01_tiger_orange' { [FitRedraw]::Outline2($px, $W, $H, 4, [int]-16250872, 3, $false) }
        '04_eagle_tiger'  { [FitRedraw]::Outline2($px, $W, $H, 4, [int]-724502, 4, $false) }
    }
    $full = [ImageOps]::FromPixels($px, $W, $H)
    foreach ($r in $rows) {
        $piece = $full.Clone((New-Object Drawing.Rectangle -ArgumentList ([int]$r.X - 64), ([int]$r.Y - 64), ([int]$r.W), ([int]$r.H)), [Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $piece.Save((Join-Path $out "$($r.Key).png"), [Drawing.Imaging.ImageFormat]::Png); $piece.Dispose()
    }
    $full.Save((Join-Path $out "placed_$name.png"), [Drawing.Imaging.ImageFormat]::Png); $full.Dispose(); $cut.Dispose()
    "placed $name"
}
