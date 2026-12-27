param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path, [int]$S = 4, [double]$LogoScale = 0.72)
# The startup logos at a small size, sepia-toned, in a projected-film frame
# drawn here (gate, sprocket holes, vignette, grain, faint scratches), so the
# low-resolution logo is never shown large. Writes texture_logos\<key>.png.
Add-Type -AssemblyName System.Drawing
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs') -ReferencedAssemblies System.Drawing
$cat = Import-Csv (Join-Path $Root 'texture_sort\categories.csv')
$keyOf = @{}; foreach ($r in $cat) { $keyOf[[int]$r.N] = $r.Key }
$dump = Join-Path $Root 'texture_dump'
$out = Join-Path $Root 'texture_logos'
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
New-Item -ItemType Directory $out | Out-Null

# Logos: texture numbers and their place in texture pixels (Harmonix is two).
$logos = @(
    @{ Name = 'backbone'; Parts = @(@{ N = 119; X = 0 }) },
    @{ Name = 'mtv'; Parts = @(@{ N = 380; X = 0 }) },
    @{ Name = 'ea'; Parts = @(@{ N = 469; X = 0 }) },
    @{ Name = 'harmonix'; Parts = @(@{ N = 506; X = 0 }, @{ N = 507; X = 256 }) }
)

function Sepia([int[]]$px) {
    for ($i = 0; $i -lt $px.Length; $i++) {
        $p = $px[$i]; $a = ($p -shr 24) -band 255
        $l = 0.30 * (($p -shr 16) -band 255) + 0.59 * (($p -shr 8) -band 255) + 0.11 * ($p -band 255)
        $r = [math]::Min(255, [int]($l * 1.07 + 18)); $g = [math]::Min(255, [int]($l * 0.88 + 12)); $b = [math]::Min(255, [int]($l * 0.62 + 4))
        $px[$i] = ($a -shl 24) -bor ($r -shl 16) -bor ($g -shl 8) -bor $b
    }
}

foreach ($logo in $logos) {
    # The logo as the game has it, joined.
    $imgs = foreach ($p in $logo.Parts) { [Drawing.Bitmap]::FromFile("$dump\$($keyOf[$p.N]).png") }
    $w = 0; $h = 0; for ($k = 0; $k -lt $imgs.Count; $k++) { $w = [math]::Max($w, $logo.Parts[$k].X + $imgs[$k].Width); $h = [math]::Max($h, $imgs[$k].Height) }
    $src = New-Object Drawing.Bitmap -ArgumentList ([int]$w), ([int]$h)
    $g = [Drawing.Graphics]::FromImage($src); $g.CompositingMode = 'SourceCopy'
    for ($k = 0; $k -lt $imgs.Count; $k++) { $g.DrawImage($imgs[$k], $logo.Parts[$k].X, 0, $imgs[$k].Width, $imgs[$k].Height) }
    $g.Dispose()
    # Its background: the colour of its corner (white or black).
    $corner = $src.GetPixel(1, 1); $paper = ($corner.R + $corner.G + $corner.B) / 3 -gt 128

    $W = $w * $S; $H = $h * $S
    $canvas = New-Object Drawing.Bitmap -ArgumentList $W, $H, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($canvas)
    $g.SmoothingMode = 'AntiAlias'
    $base = if ($paper) { [Drawing.Color]::FromArgb(236, 222, 196) } else { [Drawing.Color]::FromArgb(24, 18, 12) }
    # The strip: dark film, or for a logo on a white page (which the game
    # draws around it) white, so the frame sits on the page.
    $g.Clear([Drawing.Color]::FromArgb(14, 10, 7))
    # The film: a strip with sprocket holes top and bottom, the picture gate
    # between them in the logo's own background, sepia.
    $strip = [math]::Max(6, [int]($H * 0.11))
    $gate = New-Object Drawing.Rectangle -ArgumentList ([int]($W * 0.04)), $strip, ([int]($W * 0.92)), ($H - 2 * $strip)
    $path = New-Object Drawing.Drawing2D.GraphicsPath
    $rad = [math]::Max(4, [int]($gate.Height * 0.08))
    $path.AddArc($gate.X, $gate.Y, 2 * $rad, 2 * $rad, 180, 90); $path.AddArc($gate.Right - 2 * $rad, $gate.Y, 2 * $rad, 2 * $rad, 270, 90)
    $path.AddArc($gate.Right - 2 * $rad, $gate.Bottom - 2 * $rad, 2 * $rad, 2 * $rad, 0, 90); $path.AddArc($gate.X, $gate.Bottom - 2 * $rad, 2 * $rad, 2 * $rad, 90, 90); $path.CloseFigure()
    $g.FillPath((New-Object Drawing.SolidBrush -ArgumentList $base), $path)
    $hole = [Drawing.Color]::FromArgb(210, 196, 170)
    $hw = [math]::Max(4, [int]($strip * 0.55)); $hh = [math]::Max(3, [int]($strip * 0.42)); $step = [math]::Max($hw * 2, [int]($strip * 1.6))
    for ($x = [int]($step / 2); $x -lt $W - $hw; $x += $step) {
        foreach ($y in [int](($strip - $hh) / 2), [int]($H - $strip + ($strip - $hh) / 2)) {
            $g.FillRectangle((New-Object Drawing.SolidBrush -ArgumentList ([Drawing.Color]::FromArgb(90, $hole))), $x, $y, $hw, $hh)
        }
    }
    # The logo, smaller, centred in the gate, sepia.
    $lw = [int]($W * $LogoScale); $lh = [int]($H * $LogoScale)
    $fit = [math]::Min(($gate.Width * 0.9) / $lw, ($gate.Height * 0.9) / $lh); if ($fit -lt 1) { $lw = [int]($lw * $fit); $lh = [int]($lh * $fit) }
    $big = [ImageOps]::Bicubic($src, $lw, $lh); $lp = [ImageOps]::Pixels($big); $big.Dispose()
    Sepia $lp
    $lb = [ImageOps]::FromPixels($lp, $lw, $lh)
    $g.SetClip($path)
    $g.DrawImage($lb, [int]($gate.X + ($gate.Width - $lw) / 2), [int]($gate.Y + ($gate.Height - $lh) / 2), $lw, $lh)
    $lb.Dispose()
    # Vignette: the gate darkening towards its edges.
    $vg = New-Object Drawing.Drawing2D.PathGradientBrush -ArgumentList $path
    $vg.CenterColor = [Drawing.Color]::FromArgb(0, 0, 0, 0); $vg.SurroundColors = @([Drawing.Color]::FromArgb(150, 20, 12, 4))
    $vg.FocusScales = New-Object Drawing.PointF -ArgumentList 0.55, 0.45
    $g.FillPath($vg, $path)
    # Grain and two faint vertical scratches.
    $rng = New-Object Random -ArgumentList ($logo.Name.Length * 7919)
    for ($i = 0; $i -lt [int]($W * $H / 90); $i++) {
        $v = $rng.Next(0, 2) * 255; $g.FillRectangle((New-Object Drawing.SolidBrush -ArgumentList ([Drawing.Color]::FromArgb($rng.Next(10, 34), $v, $v, $v))), $gate.X + $rng.Next($gate.Width), $gate.Y + $rng.Next($gate.Height), 1 + $rng.Next(2), 1 + $rng.Next(2))
    }
    foreach ($k in 1, 2) {
        $sx = $gate.X + $rng.Next($gate.Width)
        $g.DrawLine((New-Object Drawing.Pen -ArgumentList @([Drawing.Color]::FromArgb(40, 240, 230, 210), [single]1.2)), $sx, $gate.Y, $sx + $rng.Next(-6, 7), $gate.Bottom)
    }
    $g.ResetClip()
    $g.DrawPath((New-Object Drawing.Pen -ArgumentList @([Drawing.Color]::FromArgb(120, 70, 52, 30), [single]([math]::Max(2, $S * 0.6)))), $path)
    $g.Dispose()

    # Cut back into the game's textures.
    for ($k = 0; $k -lt $imgs.Count; $k++) {
        $p = $logo.Parts[$k]
        $piece = $canvas.Clone((New-Object Drawing.Rectangle -ArgumentList ($p.X * $S), 0, ($imgs[$k].Width * $S), ($imgs[$k].Height * $S)), [Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $piece.Save((Join-Path $out "$($keyOf[$p.N]).png"), [Drawing.Imaging.ImageFormat]::Png); $piece.Dispose()
        $imgs[$k].Dispose()
    }
    $canvas.Save((Join-Path $out "preview_$($logo.Name).png"), [Drawing.Imaging.ImageFormat]::Png)
    $canvas.Dispose(); $src.Dispose()
    "$($logo.Name): ${W}x$H"
}
