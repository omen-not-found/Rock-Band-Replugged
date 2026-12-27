param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path, [switch]$OwnShape, [string]$RightAnchor = '', [string]$Nudge = '', [string]$FitHeight = '', [string]$Sticker = '', [string]$FitWhole = '', [string]$Despeck = '')
# -FitWhole names: the whole drawing inside the texture (one scale, nothing
# cut), placed where it overlaps the original best; outline instead of
# backing for names in -Sticker. -Despeck 'name=area': drop specks smaller.
# -FitHeight names: the drawing's whole height fits the texture's (nothing cut
# top or bottom), one scale, only the left-right place searched.
# -Sticker names: white backing filling small gaps, black outline around it.
# -Nudge 'name=dx,dy;...': moves a drawing by dx, dy texels of the game's
# texture after fitting (positive: right, down).
# -OwnShape: the redraw's own outline and transparency, nothing of the
# original kept; the drawing keeps its proportions (one scale), centred on the
# original, or for names in -RightAnchor (comma list) lined up on the right,
# so what does not fit is cut on the left.
# Fits each cut drawing in redraw_cut\<name>.png onto its original (the kit's
# drawing of that name): outline aligned by scale and position, the
# original's alpha kept, cut into the game's textures in texture_redraw2\.
# Writes texture_redraw2\compare_<name>.png: original | fitted | fitted with
# the original's outline in red.
Add-Type -AssemblyName System.Drawing
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs'), (Join-Path $PSScriptRoot 'FitRedraw.cs') -ReferencedAssemblies System.Drawing
$dump = Join-Path $Root 'texture_dump'
$out = Join-Path $Root 'texture_redraw2'
New-Item -ItemType Directory -Force $out | Out-Null
$layout = Import-Csv (Join-Path $Root 'redraw_kit\layout.csv')
foreach ($f in Get-ChildItem (Join-Path $Root 'redraw_cut') -Filter *.png) {
    $name = $f.BaseName
    $rows = @($layout | Where-Object { $_.File -eq "drawings\$name.png" })
    $parts = @(foreach ($r in $rows) { @{ Key = $r.Key; X = ([int]$r.X - 64) / 4; Y = ([int]$r.Y - 64) / 4 } })
    $imgs = @(foreach ($p in $parts) { [Drawing.Bitmap]::FromFile("$dump\$($p.Key).png") })
    $W = 0; $H = 0; for ($k = 0; $k -lt $imgs.Count; $k++) { $W = [math]::Max($W, $parts[$k].X + $imgs[$k].Width); $H = [math]::Max($H, $parts[$k].Y + $imgs[$k].Height) }
    $orig = New-Object Drawing.Bitmap -ArgumentList ([int]$W), ([int]$H)
    $g = [Drawing.Graphics]::FromImage($orig); $g.CompositingMode = 'SourceCopy'
    for ($k = 0; $k -lt $imgs.Count; $k++) { $g.DrawImage($imgs[$k], $parts[$k].X, $parts[$k].Y, $imgs[$k].Width, $imgs[$k].Height) }
    $g.Dispose()
    $op = [ImageOps]::Pixels($orig)
    $ib = [FitRedraw]::InkBox($op, $W, $H); $ix = $ib[0]; $iy = $ib[1]; $iw = $ib[2] - $ix + 1; $ih = $ib[3] - $iy + 1

    $cut = [Drawing.Bitmap]::FromFile($f.FullName); $cp = [ImageOps]::Pixels($cut)
    $bg = $cp[0]
    $fg = [FitRedraw]::Foreground($cp, $bg, 60)
    foreach ($d in $Despeck -split ';' | Where-Object { $_ }) { $dn, $da = $d -split '='; if ($dn -eq $name) { $cw0 = $cut.Width; $ch0 = $cut.Height; [FitRedraw]::RemoveSpecks($fg, $cp, $cw0, $ch0, [int]$da, $bg); $cut.Dispose(); $cut = [ImageOps]::FromPixels($cp, $cw0, $ch0) } }
    $fb = [FitRedraw]::FgBox($fg, $cut.Width, 0, 0, $cut.Width - 1, $cut.Height - 1)
    $sx0 = $fb[0]; $sy0 = $fb[1]; $sw0 = $fb[2] - $fb[0] + 1; $sh0 = $fb[3] - $fb[1] + 1
    if ($OwnShape) {
        # A start with the original's proportions, as tall as the drawing,
        # centred on it; Refine then changes scale for both axes together.
        $cx0 = $sx0 + $sw0 / 2; $sw0 = $sh0 * $iw / $ih; $sx0 = $cx0 - $sw0 / 2
    }
    if (($FitWhole -split ',') -contains $name) {
        # Sheet pixels per texel so the drawing (plus room for the outline)
        # fits the texture both ways; then the best place within the slack.
        $fw = $fb[2] - $fb[0] + 1; $fh = $fb[3] - $fb[1] + 1
        $k = [math]::Max($fw / ($W - 3), $fh / ($H - 3))
        $bestI = -1; $best = $null
        $slx = $W * $k - $fw; $sly = $H * $k - $fh
        for ($tx = 0; $tx -le 1.0001; $tx += 0.04) { for ($ty = 0; $ty -le 1.0001; $ty += 0.1) {
            $sx = $fb[0] - $slx * $tx; $sy = $fb[1] - $sly * $ty
            $q = [FitRedraw]::Score($cp, $fg, $cut.Width, $sx + $ix * $k, $sy + $iy * $k, $iw * $k, $ih * $k, $op, $W, $ix, $iy, $iw, $ih, 48, 48)
            if ($q[1] -gt $bestI) { $bestI = $q[1]; $best = @(($sx + $ix * $k), ($sy + $iy * $k), ($iw * $k), ($ih * $k), $q[1]) }
        } }
        $r = $best
    } elseif (($FitHeight -split ',') -contains $name) {
        # Whole height in the texture: texture height H texels = drawing height.
        $k = $sh0 / $H; $sy = $sy0
        $bestX = $sx0; $bestI = -1
        for ($dx = -0.6; $dx -le 0.6; $dx += 0.01) {
            $sx = $cx0 - $W * $k / 2 + $dx * $W * $k
            # Region of the original's ink box on the sheet.
            $q = [FitRedraw]::Score($cp, $fg, $cut.Width, $sx + $ix * $k, $sy + $iy * $k, $iw * $k, $ih * $k, $op, $W, $ix, $iy, $iw, $ih, 48, 48)
            if ($q[1] -gt $bestI) { $bestI = $q[1]; $bestX = $sx }
        }
        $r = @(($bestX + $ix * $k), ($sy + $iy * $k), ($iw * $k), ($ih * $k), $bestI)
    } else {
    $r = [FitRedraw]::Refine($cp, $fg, $cut.Width, $sx0, $sy0, $sw0, $sh0, $op, $W, $ix, $iy, $iw, $ih)
    }
    $kx = $r[2] / $iw; $ky = $r[3] / $ih
    foreach ($n in $Nudge -split ';' | Where-Object { $_ }) {
        $nn, $v = $n -split '='; if ($nn -ne $name) { continue }
        $d = $v -split ',' | ForEach-Object { [double]$_ }
        # Moving the drawing right means taking the source from further left.
        $r[0] -= $d[0] * $kx; $r[1] -= $d[1] * $ky
    }
    $src = New-Object Drawing.RectangleF -ArgumentList ([single]($r[0] - $ix * $kx)), ([single]($r[1] - $iy * $ky)), ([single]($W * $kx)), ([single]($H * $ky))
    $fit = New-Object Drawing.Bitmap -ArgumentList ($W * 4), ($H * 4)
    $g = [Drawing.Graphics]::FromImage($fit); $g.Clear([Drawing.Color]::FromArgb($bg)); $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'
    $g.DrawImage($cut, (New-Object Drawing.RectangleF -ArgumentList 0, 0, ($W * 4), ($H * 4)), $src, [Drawing.GraphicsUnit]::Pixel); $g.Dispose()
    $fp = [ImageOps]::Pixels($fit)
    $up = [ImageOps]::Bicubic($orig, $W * 4, $H * 4); $uo = [ImageOps]::Pixels($up)
    if ($OwnShape) { [FitRedraw]::OwnAlpha($fp, $W * 4, $H * 4, $bg) } else { [FitRedraw]::TrimToOriginal($fp, $uo, $bg) }
    if (($Sticker -split ',') -contains $name) { $close = if ($name -eq '01_tiger_orange') { 2 } else { 10 }; if (($FitWhole -split ',') -contains $name) { [FitRedraw]::Outline($fp, $W * 4, $H * 4, 4) } else { [FitRedraw]::Backing($fp, $W * 4, $H * 4, $close, 5) } }
    $fitted = [ImageOps]::FromPixels($fp, $W * 4, $H * 4)
    for ($k = 0; $k -lt $parts.Count; $k++) {
        $p = $parts[$k]
        $c = $fitted.Clone((New-Object Drawing.Rectangle -ArgumentList ($p.X * 4), ($p.Y * 4), ($imgs[$k].Width * 4), ($imgs[$k].Height * 4)), [Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $c.Save((Join-Path $out "$($p.Key).png"), [Drawing.Imaging.ImageFormat]::Png); $c.Dispose()
    }
    # Comparison on grey: original, fitted, fitted with the original's outline.
    $cw = $W * 4; $ch = $H * 4
    $cmp = New-Object Drawing.Bitmap -ArgumentList (3 * $cw + 40), $ch
    $g = [Drawing.Graphics]::FromImage($cmp); $g.Clear([Drawing.Color]::FromArgb(96, 98, 110))
    $ov = [ImageOps]::FromPixels([FitRedraw]::EdgeOverlay($fp, $uo, $cw, $ch), $cw, $ch)
    $g.DrawImage($up, 0, 0, $cw, $ch); $g.DrawImage($fitted, $cw + 20, 0, $cw, $ch); $g.DrawImage($ov, 2 * $cw + 40, 0, $cw, $ch)
    $g.Dispose(); $ov.Dispose()
    $cmp.Save((Join-Path $out "compare_$name.png"), [Drawing.Imaging.ImageFormat]::Png)
    "{0,-20} outline overlap {1:P0}" -f $name, $r[4]
    $cmp.Dispose(); $fitted.Dispose(); $fit.Dispose(); $up.Dispose(); $cut.Dispose(); $orig.Dispose(); foreach ($i in $imgs) { $i.Dispose() }
}
