param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path)
# Small hand-made textures for the pack, into texture_extras\:
#  - the main menu's selection bar (557, 256x16), a new design;
#  - the Backbone page's white edges and its studio line (382, 401, 280) in black;
Add-Type -AssemblyName System.Drawing, PresentationCore, WindowsBase
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs'), (Join-Path $PSScriptRoot 'TextWpf.cs') -ReferencedAssemblies System.Drawing, PresentationCore, WindowsBase, System.Xaml
$cat = Import-Csv (Join-Path $Root 'texture_sort\categories.csv')
$keyOf = @{}; foreach ($r in $cat) { $keyOf[[int]$r.N] = $r.Key }
$out = Join-Path $Root 'texture_extras'
New-Item -ItemType Directory -Force $out | Out-Null

# Selection bar: 4x, vertical gold gradient with a bright top edge, a darker
# bottom edge, and fine horizontal brushing (same along its length, so the
# pieces the game lays side by side meet without seams).
$W = 1024; $H = 64
$bar = New-Object Drawing.Bitmap -ArgumentList $W, $H
$rng = New-Object Random -ArgumentList 11
$rows = for ($y = 0; $y -lt $H; $y++) { $rng.NextDouble() * 0.08 - 0.04 }
for ($y = 0; $y -lt $H; $y++) {
    $t = $y / ($H - 1)
    # Gold: bright near the top, deep amber at the bottom.
    $r = 255 * (1 - 0.18 * $t); $g = 214 * (1 - 0.42 * $t); $b = 40 * (1 - 0.6 * $t)
    $k = 1 + $rows[$y]
    if ($y -le 3) { $k += 0.18 * (1 - $y / 4) }        # highlight line
    if ($y -ge $H - 5) { $k -= 0.35 * (($y - ($H - 5)) / 4) }  # shadow line
    $cr = [math]::Min(255, [int]($r * $k)); $cg = [math]::Min(255, [int]($g * $k)); $cb = [math]::Min(255, [int]($b * $k))
    # The game draws the bar as two quads, each stretching the whole texture
    # (left and right of the selected word, TRACE_SPRITES), so both ends fade:
    # soft edges beside the word instead of hard vertical lines.
    for ($x = 0; $x -lt $W; $x++) {
        $e = [math]::Min($x, $W - 1 - $x) / ($W * 0.16)
        $f = if ($e -ge 1) { 1.0 } else { $e * $e * (3 - 2 * $e) }
        $bar.SetPixel($x, $y, [Drawing.Color]::FromArgb([int](235 * $f), $cr, $cg, $cb))
    }
}
$bar.Save((Join-Path $out "$($keyOf[557]).png"), [Drawing.Imaging.ImageFormat]::Png); $bar.Dispose()

# Backbone page edges and line: black.
foreach ($n in 382, 401, 280) {
    $r = $cat | Where-Object { [int]$_.N -eq $n }
    $b = New-Object Drawing.Bitmap -ArgumentList ([int]$r.W * 4), ([int]$r.H * 4)
    $g = [Drawing.Graphics]::FromImage($b); $g.Clear([Drawing.Color]::Black); $g.Dispose()
    $b.Save((Join-Path $out "$($r.Key).png"), [Drawing.Imaging.ImageFormat]::Png); $b.Dispose()
}

"extras: bar, backbone edges"
