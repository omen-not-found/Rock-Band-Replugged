param([int]$N, [string]$Font = 'Segoe UI', [string]$Style = 'Bold', [string]$Out,
      [string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path,
      # A new letter narrower than the original's may be widened up to this
      # much to fill it (the game spaces letters by the original's width, so a
      # narrow r or t leaves a gap). 1: never widened.
      [double]$Fill = 1.0,
      # Also write the new letters' spacing (font files only) to this file, for
      # the port to give the game (host/font_metrics.cpp): each letter then
      # keeps its own font's advance and side bearing instead of the
      # original's, and is placed in its box to match. Not used: the letters
      # fill the original's spacing as well as they can.
      [string]$Metrics)
# Rebuilds one font atlas at 4x: every glyph listed in texture_sort\fonts\map.ps1
# is drawn fresh in $Font, filling the original glyph's ink box so the game's
# spacing is unchanged; every other glyph is the original, upscaled with crisp
# edges. Also writes atlas<N>_retyped_check.png: each mapped glyph, original
# beside new, for checking.
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName PresentationCore, WindowsBase
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs'), (Join-Path $PSScriptRoot 'Glyphs.cs'), (Join-Path $PSScriptRoot 'GlyphsWpf.cs') -ReferencedAssemblies System.Drawing, PresentationCore, WindowsBase, System.Xaml
. (Join-Path $Root 'texture_sort\fonts\map.ps1')
function ConvertTo-Argb($c) {
    $o = New-Object int[] $c.Mask.Length
    for ($i = 0; $i -lt $o.Length; $i++) { if ($c.Mask[$i]) { $o[$i] = -1 } }
    return ,$o
}
$S = 4
$cat = Import-Csv (Join-Path $Root 'texture_sort\categories.csv')
$key = ($cat | Where-Object { [int]$_.N -eq $N }).Key
$src = [Drawing.Bitmap]::FromFile((Join-Path $Root "texture_dump\$key.png"))
$boxes = @(Import-Csv (Join-Path $Root "texture_sort\fonts\atlas$N.csv"))
# The cells the game really shows round each glyph (font_from_trace.py read
# them off the game's own draws): a thin letter's box can be far narrower
# than its cell, and the new letter may use the cell.
$cellsPath = Join-Path $Root 'texture_sort\fonts\cells.json'
$cells = $null
if (Test-Path $cellsPath) { $cells = (Get-Content -Raw -Encoding UTF8 $cellsPath | ConvertFrom-Json).PSObject.Properties[[string]$N].Value }

# Base: the crisp upscale of the whole atlas, without the glyphs that are
# retyped (removed first, one pixel around their ink box, so no blurred edge
# of an old letter is left under a new one).
$pairs0 = $maps[$N] -split ' ' | Where-Object { $_ } | ForEach-Object { [int]$_.Substring($_.LastIndexOf('=') + 1).TrimEnd('^', '!', '<', '>', '_') }
$clean = New-Object Drawing.Bitmap -ArgumentList $src
$cg = [Drawing.Graphics]::FromImage($clean); $cg.CompositingMode = 'SourceCopy'
$none = New-Object Drawing.SolidBrush -ArgumentList ([Drawing.Color]::Transparent)
foreach ($n0 in $pairs0) { $b0 = $boxes[$n0]; $cg.FillRectangle($none, [int]$b0.X - 1, [int]$b0.Y - 1, [int]$b0.W + 2, [int]$b0.H + 2) }
$cg.Dispose()
$up = [ImageOps]::Bicubic($clean, $src.Width * $S, $src.Height * $S); $clean.Dispose()
$px = [ImageOps]::Pixels($up); [ImageOps]::CrispAlpha($px, 0.3, 0.7)
$px = [ImageOps]::Unsharp($px, $up.Width, $up.Height, 2, 0.5)
$atlas = [ImageOps]::FromPixels($px, $up.Width, $up.Height); $up.Dispose()

$fontStyle = [Drawing.FontStyle]$Style
$pairs = $maps[$N] -split ' ' | Where-Object { $_ } | ForEach-Object { $i = $_.LastIndexOf('='); $num = $_.Substring($i + 1); @{ Char = $_.Substring(0, $i); Box = [int]$num.TrimEnd('^', '!', '<', '>', '_'); Top = $num.Contains('^'); Squeeze = $num.Contains('!'); Dx = 0.5 * ($num.Split('>').Count - $num.Split('<').Count); Dy = 0.5 * ($num.Split('_').Count - 1) } }
# One size for the whole font: the new capitals as tall as the original's
# (the median height of the mapped capitals without descenders).
$capBoxes = @($pairs | Where-Object { $_.Char -cmatch '^[A-IK-PR-Z]$' } | ForEach-Object { [int]$boxes[$_.Box].H })
# A font of digits only: digits stand as tall as capitals.
if ($capBoxes.Count -eq 0) { $capBoxes = @($pairs | Where-Object { $_.Char -cmatch '^[0-9]$' } | ForEach-Object { [int]$boxes[$_.Box].H }) }
$cap = ($capBoxes | Sort-Object)[[math]::Floor($capBoxes.Count / 2)] * $S
# Lowercase gets its own size, so its x-height matches the original's: fonts
# differ in how tall small letters are next to capitals, and a lowercase
# letter taller than its box would be cut.
$xBoxes = $pairs | Where-Object { $_.Char -cmatch '^[acemnorsuvwxz]$' } | ForEach-Object { [int]$boxes[$_.Box].H }
$xOrig = if ($xBoxes) { ($xBoxes | Sort-Object)[[math]::Floor(@($xBoxes).Count / 2)] * $S } else { 0 }
$lowerCap = $cap
if ($xOrig -gt 0 -and $Font -match '\.(otf|ttf)$') {
    # The new font's x-height at the capitals' size, from its "x".
    $probe = [GlyphsWpf]::Render('x', $Font, [double]$cap)
    if ($probe) { $lowerCap = $cap * $xOrig / ($probe.H - 2) }
}
$metricLines = New-Object System.Collections.Generic.List[string]
$g = [Drawing.Graphics]::FromImage($atlas)
$g.CompositingMode = 'SourceCopy'
foreach ($p in $pairs) {
    $b = $boxes[$p.Box]
    $bx = [int]$b.X * $S; $by = [int]$b.Y * $S; $bw = [int]$b.W * $S; $bh = [int]$b.H * $S
    # Clear the old glyph (its ink box, one source pixel around it).
    $g.FillRectangle((New-Object Drawing.SolidBrush -ArgumentList ([Drawing.Color]::Transparent)), $bx - $S, $by - $S, $bw + 2 * $S, $bh + 2 * $S)
    # The new glyph at the font's own proportions, drawn four times larger
    # and scaled down for smooth edges; bottom on the original's bottom (its
    # baseline, or the end of its descender), centred across the box, and
    # only made smaller (never stretched) if it would not fit.
    if ($Font -match '\.(otf|ttf)$') {
        # A font file, drawn through WPF at the final size (already smooth).
        $size = if ($p.Char -cmatch '^[a-z]$') { $lowerCap } else { $cap }
        $wg = [GlyphsWpf]::Render($p.Char, $Font, [double]$size)
        if ($null -eq $wg) { "no glyph for $($p.Char) in $Font"; continue }
        $gb = [ImageOps]::FromPixels($wg.Pixels, $wg.W, $wg.H); $tw = [double]$wg.W; $th = [double]$wg.H
        if ($p.Squeeze) {
            # A letter with a long swash: keep only its left part, as wide as
            # this font's H, so the body keeps its proportions.
            $hw = [GlyphsWpf]::Render('H', $Font, [double]$size)
            if ($hw -and $hw.W -lt $wg.W) {
                $cut = $gb.Clone((New-Object Drawing.Rectangle -ArgumentList 0, 0, $hw.W, $wg.H), [Drawing.Imaging.PixelFormat]::Format32bppArgb)
                $gb.Dispose(); $gb = $cut; $tw = [double]$hw.W
            }
        }
    } else {
        $glyph = [Glyphs]::Render($p.Char, $Font, $fontStyle, $cap * 4.0)
        $gb = [ImageOps]::FromPixels((ConvertTo-Argb $glyph), $glyph.W, $glyph.H)
        $tw = $glyph.W / 4.0; $th = $glyph.H / 4.0
    }
    # The game shows the original glyph's box and about half a source pixel
    # around it (the text quads' texture coordinates), so the new letter must
    # fit in that. Height: scaled down by what overshoots (round letters, a
    # few percent). Width: a letter a little wider is narrowed, by at most 15%,
    # which does not show; only beyond that is it made smaller as well.
    $limW = $bw + 0.8 * $S; $limH = $bh + 0.8 * $S
    $clip = New-Object Drawing.RectangleF -ArgumentList ([single]($bx - 0.4 * $S)), ([single]($by - 0.4 * $S)), ([single]($bw + 0.8 * $S)), ([single]($bh + 0.8 * $S))
    $cellOf = if ($cells) { $cells.PSObject.Properties[[string]$p.Box] } else { $null }
    # Not f: its cell reaches over its neighbours (the game's own f is a thin
    # stem), and a full-width f overlaps the letter before it ("If").
    if ($cellOf -and $p.Char -cne 'f') {
        # As wide as the cell allows round the box's own centre, a quarter
        # source pixel inside its edges.
        $c = $cellOf.Value; $mid = $bx + $bw / 2
        $half = [math]::Min($mid - ($c[0] + 0.25) * $S, ($c[2] - 0.25) * $S - $mid)
        if (2 * $half -gt $limW) {
            $limW = 2 * $half
            $clip = New-Object Drawing.RectangleF -ArgumentList ([single]($mid - $half)), ([single]($by - 0.4 * $S)), ([single](2 * $half)), ([single]($bh + 0.8 * $S))
        }
    }
    if ($Metrics -and -not $p.Squeeze) {
        # The spacing is the new font's: a letter may use its whole cell (the
        # box and about a source pixel each side) without touching others.
        $limW = $bw + 2.2 * $S
        $clip = New-Object Drawing.RectangleF -ArgumentList ([single]($bx - 1.1 * $S)), ([single]($by - 0.4 * $S)), ([single]$limW), ([single]($bh + 0.8 * $S))
    } elseif ($p.Char -ceq 'f') {
        # f: a little wider than its thin box (not the whole cell, which
        # reaches over its neighbours).
        $limW = $bw + 1.4 * $S
        $clip = New-Object Drawing.RectangleF -ArgumentList ([single]($bx - 0.7 * $S)), ([single]($by - 0.4 * $S)), ([single]$limW), ([single]($bh + 0.8 * $S))
    }
    if ($th -gt $limH) { $f = $limH / $th; $tw *= $f; $th *= $f }
    if ($tw -gt $limW) {
        $sx = $limW / $tw
        # Thin letters (f, r, t...) take more narrowing: their cells are tight.
        # f is only narrowed, never made smaller: its box is the game's thin
        # stem, and a smaller f stands short beside its neighbours ("off").
        $most = if ($p.Char -ceq 'f') { 0.0 } elseif ($p.Char -cmatch '^[ijlrt1I]$') { 0.7 } else { 0.85 }
        if ($sx -lt $most) { $f = $sx / $most; $th *= $f }
        $tw = $limW
    }
    # r, t and l fill all of it: the original's long arms set their spacing.
    if (-not $Metrics -and $Fill -gt 1.0 -and $tw -lt $bw) { $tw = if ($p.Char -cmatch '^[rtl]$') { [double]$bw } else { [math]::Min([double]$bw, $tw * $Fill) } }
    $g.CompositingMode = 'SourceOver'
    $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'
    # Kept inside its own box (half a source pixel around it): the game reads
    # a little around each glyph, and a letter poking out shows as a mark on
    # its neighbour in the atlas.
    $g.SetClip($clip)
    # Nudges from the map: each < or > half a source pixel left or right,
    # each _ half a pixel down.
    $drawX = $bx + ($bw - $tw) / 2
    if ($Metrics -and $wg -and -not $p.Squeeze) {
        # The game puts the box's left edge at the pen plus a whole number of
        # pixels and moves the pen a whole number: the new letter is shifted
        # (less than half a pixel) so its ink starts where the font puts it.
        $kx = $tw / $wg.W
        $want = ($wg.Bearing * $kx - ($drawX + $kx - $bx)) / $S
        $offset = [math]::Round($want)
        $drawX += ($want - $offset) * $S
        $advance = [math]::Max(1, [math]::Round($wg.Advance * $kx / $S))
        $metricLines.Add("$([char]::ConvertToUtf32($p.Char, 0)) $($b.X) $($b.Y) $($b.W) $($b.H) $advance $offset  # $($p.Char)")
    }
    $g.DrawImage($gb, [single]($drawX + $p.Dx * $S), [single]($(if ($p.Top) { $by } else { $by + $bh - $th + 0.4 * $S }) + $p.Dy * $S), [single]$tw, [single]$th)
    $g.ResetClip()
    $g.CompositingMode = 'SourceCopy'
    $gb.Dispose()
}
$g.Dispose()
$atlas.Save($Out, [Drawing.Imaging.ImageFormat]::Png)
if ($Metrics) {
    $head = "# Sheet $N ($key) retyped in $([IO.Path]::GetFileName($Font)): character x y width height advance offset"
    [IO.File]::WriteAllLines($Metrics, [string[]](@($head) + $metricLines), (New-Object Text.UTF8Encoding $false))
}

# Check sheet: original glyph (left) and new (right) for every mapped one.
$cell = 96; $cols = 12
$sheet = New-Object Drawing.Bitmap -ArgumentList ($cols * $cell), ([math]::Ceiling($pairs.Count / $cols) * $cell)
$sg = [Drawing.Graphics]::FromImage($sheet); $sg.Clear([Drawing.Color]::FromArgb(30, 30, 40))
$sg.InterpolationMode = 'NearestNeighbor'; $sg.PixelOffsetMode = 'Half'
$k = 0
foreach ($p in $pairs) {
    $b = $boxes[$p.Box]; $x = ($k % $cols) * $cell; $y = [math]::Floor($k / $cols) * $cell
    $sc = [math]::Min(80 / [int]$b.H, 40 / [int]$b.W)
    $dw = [int]([int]$b.W * $sc); $dh = [int]([int]$b.H * $sc)
    $sg.DrawImage($src, (New-Object Drawing.Rectangle -ArgumentList ($x + 2), ($y + 8), $dw, $dh), (New-Object Drawing.Rectangle -ArgumentList ([int]$b.X), ([int]$b.Y), ([int]$b.W), ([int]$b.H)), [Drawing.GraphicsUnit]::Pixel)
    $sg.DrawImage($atlas, (New-Object Drawing.Rectangle -ArgumentList ($x + 6 + $dw), ($y + 8), $dw, $dh), (New-Object Drawing.Rectangle -ArgumentList ([int]$b.X * $S), ([int]$b.Y * $S), ([int]$b.W * $S), ([int]$b.H * $S)), [Drawing.GraphicsUnit]::Pixel)
    $k++
}
$sg.Dispose(); $sheet.Save((Join-Path $Root "texture_sort\fonts\atlas${N}_retyped_check.png"), [Drawing.Imaging.ImageFormat]::Png); $sheet.Dispose()
$atlas.Dispose(); $src.Dispose()
"atlas $N : $($pairs.Count) glyphs retyped in $Font $Style -> $Out"








