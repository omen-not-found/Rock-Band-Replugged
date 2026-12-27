param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path, [int]$Scale = 8)
# Draws the flat icons fresh (IconDraw.cs) into texture_icons\, named by
# pack key, plus button-prompt variants for Xbox- and Switch-style pads in
# texture_icons\variants\ with a variant-<style>.ini for each.
Add-Type -AssemblyName System.Drawing, PresentationCore, WindowsBase
Add-Type -Path (Join-Path $PSScriptRoot 'IconDraw.cs') -ReferencedAssemblies PresentationCore, WindowsBase, System.Xaml, System.Core
[IconDraw]::LabelFont = (Join-Path $Root '..\tools\fonts\texgyre\x\qag2_501otf\texgyreadventor-bold.otf')
$cat = Import-Csv (Join-Path $Root 'texture_sort\categories.csv')
$keyOf = @{}; foreach ($r in $cat) { $keyOf[[int]$r.N] = $r.Key }
$out = Join-Path $Root 'texture_icons'
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
New-Item -ItemType Directory -Path $out, "$out\variants" | Out-Null
function F([int]$n) { Join-Path $out "$($keyOf[$n]).png" }

# Each headstock oriented as on the game's own icon.
function Orient([double]$a, [bool]$m) { [IconDraw]::Angle = $a; [IconDraw]::Mirror = $m }
Orient -22 $true;  [IconDraw]::InstrumentBadge((F 227), 64, 'guitar', $Scale)
Orient -22 $true;  [IconDraw]::InstrumentBadge((F 524), 64, 'bass', $Scale)
[IconDraw]::InstrumentBadge((F 205), 64, 'drums', $Scale)
[IconDraw]::InstrumentBadge((F 231), 64, 'mic', $Scale)
Orient -62 $true;  [IconDraw]::InstrumentBadge((F 159), 32, 'guitar', $Scale)
Orient -62 $false; [IconDraw]::InstrumentBadge((F 196), 32, 'guitar', $Scale)
Orient -18 $true;  [IconDraw]::BareHeadstock((F 74), 6, $Scale)
Orient -18 $false; [IconDraw]::BareHeadstock((F 519), 4, $Scale)
[IconDraw]::Disc((F 6), 32, 11.9, [Windows.Media.Color]::FromRgb(250, 250, 250), $Scale)
[IconDraw]::Disc((F 492), 32, 15.9, [Windows.Media.Color]::FromRgb(255, 244, 0), $Scale)
[IconDraw]::RingDisc((F 457), $Scale)
[IconDraw]::Outline((F 471), $Scale)
[IconDraw]::Frame((F 164), $Scale)
[IconDraw]::Check((F 350), $false, $Scale)
[IconDraw]::Check((F 363), $true, $Scale)
[IconDraw]::Cursor((F 347), $Scale)

# The four tiles: each in the original tile's own colour (its centre).
$src = [Drawing.Bitmap]::FromFile((Join-Path $Root "texture_dump\$($keyOf[570]).png"))
$colors = foreach ($p in @(@(16, 16), @(48, 16), @(16, 48), @(48, 48))) { $c = $src.GetPixel($p[0], $p[1]); [Windows.Media.Color]::FromRgb($c.R, $c.G, $c.B) }
$src.Dispose()
[IconDraw]::Tiles((F 570), [Windows.Media.Color[]]$colors, $Scale)

# Buttons: box positions from the atlas reading (texture_sort\fonts\atlas340.csv).
$boxes = Import-Csv (Join-Path $Root 'texture_sort\fonts\atlas340.csv') | ForEach-Object { [double]$_.X - 0.5; [double]$_.Y - 0.5; [double]$_.W + 1; [double]$_.H + 1 }
$key = $keyOf[340]
[IconDraw]::Buttons((F 340), [double[]]$boxes, 'psp', $Scale)
foreach ($style in 'xbox', 'switch', 'keyboard') {
    New-Item -ItemType Directory -Path "$out\variants\$style" | Out-Null
    [IconDraw]::Buttons("$out\variants\$style\$key.png", [double[]]$boxes, $style, $Scale)
    "[options]`r`nversion = 1`r`nhash = xxh64`r`nignoreAddress = true`r`n`r`n[hashes]`r`n$key = variants/$style/$key.png`r`n" |
        Out-File -Encoding ascii "$out\variant-$style.ini"
}
"icons: $((Get-ChildItem $out -Filter *.png).Count) textures, variants: xbox, switch, keyboard"
