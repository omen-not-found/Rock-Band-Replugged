param([int]$N, [string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path, [int]$Threshold = 96)
# Reads one font atlas: finds its glyph boxes, guesses each character, and
# writes texture_sort\fonts\atlas<N>.csv plus a sheet (atlas<N>_check.png)
# showing every glyph next to its guess, numbered, for checking by eye.
Add-Type -AssemblyName System.Drawing
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs'), (Join-Path $PSScriptRoot 'Glyphs.cs') -ReferencedAssemblies System.Drawing
$cat = Import-Csv (Join-Path $Root 'texture_sort\categories.csv')
$key = ($cat | Where-Object { [int]$_.N -eq $N }).Key
$bmp = [Drawing.Bitmap]::FromFile((Join-Path $Root "texture_dump\$key.png"))
$w = $bmp.Width; $h = $bmp.Height
$px = [ImageOps]::Pixels($bmp)
$boxes = [Glyphs]::Segment($px, $w, $h, $Threshold)

# Cap height: the most common glyph height (capitals and digits share it).
$cap = [double](($boxes | Where-Object { $_.H -ge 6 } | Group-Object H | Sort-Object Count -Descending | Select-Object -First 1).Name)
# By code point: Windows PowerShell reads this file as ANSI, and takes curly
# quotes in a literal for real quote marks.
$codes = @(0x21..0x7E) + @(0xA1..0xAC) + @(0xAE..0xFF) +
    @(0x102, 0x103, 0x106, 0x107, 0x10C, 0x10D, 0x110, 0x111, 0x118, 0x119, 0x11A, 0x11B, 0x11E, 0x11F, 0x130, 0x131,
      0x141, 0x142, 0x143, 0x144, 0x147, 0x148, 0x150, 0x151, 0x152, 0x153, 0x158, 0x159, 0x15A, 0x15B, 0x15E, 0x15F,
      0x160, 0x161, 0x162, 0x163, 0x164, 0x165, 0x16E, 0x16F, 0x170, 0x171, 0x178, 0x179, 0x17A, 0x17B, 0x17C, 0x17D,
      0x17E, 0x192, 0x2C6, 0x2C7, 0x2D8, 0x2D9, 0x2DA, 0x2DB, 0x2DC, 0x2DD, 0x394, 0x3A0, 0x3A3, 0x3A9, 0x3C0, 0x3BC,
      0x2013, 0x2014, 0x2018, 0x2019, 0x201A, 0x201C, 0x201D, 0x201E, 0x2020, 0x2021, 0x2022, 0x2026, 0x2030, 0x2039,
      0x203A, 0x20AC, 0x2122, 0x2202, 0x2206, 0x220F, 0x2211, 0x221A, 0x221E, 0x222B, 0x2248, 0x2260, 0x2264, 0x2265,
      0x25CA, 0xFB01, 0xFB02)
$chars = $codes | ForEach-Object { [string][char]$_ }
$fonts = 'Segoe UI', 'Arial', 'Verdana', 'Bahnschrift', 'Tahoma'
$cands = foreach ($f in $fonts) { foreach ($c in $chars) { $r = [Glyphs]::Render($c, $f, [Drawing.FontStyle]::Bold, $cap); if ($r) { $r } } }

$rows = for ($i = 0; $i -lt $boxes.Count; $i++) {
    $b = $boxes[$i]
    $m = [Glyphs]::Mask($px, $w, $b, $Threshold)
    $best = $null; $bestCost = 1e9; $second = $null
    foreach ($c in $cands) {
        $cost = [Glyphs]::Cost($m, $b.W, $b.H, $c)
        if ($cost -lt $bestCost) { if ($best -and $best.Char -ne $c.Char) { $second = $best.Char }; $bestCost = $cost; $best = $c }
    }
    [pscustomobject]@{ I = $i; X = $b.X; Y = $b.Y; W = $b.W; H = $b.H; Char = $best.Char; Alt = $second; Cost = [math]::Round($bestCost, 2) }
}
$dir = Join-Path $Root 'texture_sort\fonts'
$rows | Export-Csv -NoTypeInformation -Encoding UTF8 (Join-Path $dir "atlas$N.csv")

# Check sheet: each glyph scaled up, with its number and guess.
$cell = 64; $cols = 20
$sheet = New-Object Drawing.Bitmap -ArgumentList ($cols * $cell), ([math]::Ceiling($rows.Count / $cols) * $cell)
$g = [Drawing.Graphics]::FromImage($sheet); $g.Clear([Drawing.Color]::FromArgb(30, 30, 40))
$g.InterpolationMode = 'NearestNeighbor'; $g.PixelOffsetMode = 'Half'
$small = New-Object Drawing.Font -ArgumentList 'Arial', 8
$big = New-Object Drawing.Font -ArgumentList 'Segoe UI', 14, ([Drawing.FontStyle]::Bold)
foreach ($r in $rows) {
    $x = ($r.I % $cols) * $cell; $y = [math]::Floor($r.I / $cols) * $cell
    $s = [math]::Min(36 / $r.H, 30 / $r.W)
    $g.DrawImage($bmp, (New-Object Drawing.Rectangle -ArgumentList ($x + 2), ($y + 12), ([int]($r.W * $s)), ([int]($r.H * $s))),
        (New-Object Drawing.Rectangle -ArgumentList $r.X, $r.Y, $r.W, $r.H), [Drawing.GraphicsUnit]::Pixel)
    $g.DrawString("$($r.I)", $small, [Drawing.Brushes]::Gray, $x + 1, $y)
    $brush = if ($r.Cost -gt 0.55) { [Drawing.Brushes]::OrangeRed } else { [Drawing.Brushes]::Yellow }
    $g.DrawString($r.Char, $big, $brush, $x + 36, $y + 18)
}
$g.Dispose(); $sheet.Save((Join-Path $dir "atlas${N}_check.png"), [Drawing.Imaging.ImageFormat]::Png); $sheet.Dispose(); $bmp.Dispose()
"atlas $N : $($boxes.Count) glyphs, cap height $cap px, unsure (orange) $(($rows | Where-Object Cost -gt 0.55).Count)"
