param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path)
# Builds texture_hd2 from the dump, one treatment per category
# (texture_sort\categories.csv):
#   surface  the photo AI upscale already in texture_hd
#   art      half photo AI, a quarter illustration AI, a quarter smooth
#   font, icon, logo  smooth upscale with crisp outlines and light sharpening
#   text     half illustration AI, half smooth
#   ui       smooth upscale
# Drawings the game splits into pieces are joined first and cut apart after.
# A drawing restored by hand (tiger_redraw) replaces its pieces at the end.
$ErrorActionPreference = 'Continue'
Add-Type -AssemblyName System.Drawing
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs') -ReferencedAssemblies System.Drawing
$dump = Join-Path $Root 'texture_dump'
$sort = Join-Path $Root 'texture_sort'
$out = Join-Path $Root 'texture_hd2'
$work = Join-Path $Root 'texture_work'
foreach ($d in $out, $work) { if (Test-Path $d) { Remove-Item -Recurse -Force $d }; New-Item -ItemType Directory $d | Out-Null }
Copy-Item (Join-Path $Root 'texture_hd\*') $out
$cat = Import-Csv (Join-Path $sort 'categories.csv')
$keyOf = @{}; foreach ($r in $cat) { $keyOf[[int]$r.N] = $r.Key }

function Save-Pixels([int[]]$px, [int]$w, [int]$h, [string]$path) {
    $b = [ImageOps]::FromPixels($px, $w, $h); $b.Save($path, [Drawing.Imaging.ImageFormat]::Png); $b.Dispose()
}
function Smooth4([string]$key) {
    $o = [Drawing.Bitmap]::FromFile("$dump\$key.png")
    $b = [ImageOps]::Bicubic($o, $o.Width * 4, $o.Height * 4); $o.Dispose()
    $px = [ImageOps]::Pixels($b); $w = $b.Width; $h = $b.Height; $b.Dispose()
    return @{ Px = $px; W = $w; H = $h }
}

# --- Drawings: join pieces, run both AI models, blend, cut apart.
$groups = @(
    @{ Name = 'eagle'; Parts = @(@{ N = 479; X = 0; Y = 3 }, @{ N = 139; X = 0; Y = 64 }, @{ N = 300; X = 32; Y = 0 }) },
    @{ Name = 'ink_strip'; Parts = @(@{ N = 548; X = 0; Y = 0 }, @{ N = 107; X = 256; Y = 0 }) }
)
$skip = @{ 310 = $true; 547 = $true }  # the tiger: restored by hand
$artSrc = Join-Path $work 'art_src'; New-Item -ItemType Directory $artSrc | Out-Null
$pieces = @{}
foreach ($g in $groups) {
    $imgs = foreach ($p in $g.Parts) { $skip[$p.N] = $true; [Drawing.Image]::FromFile("$dump\$($keyOf[$p.N]).png") }
    $w = 0; $h = 0
    for ($k = 0; $k -lt $g.Parts.Count; $k++) { $w = [math]::Max($w, $g.Parts[$k].X + $imgs[$k].Width); $h = [math]::Max($h, $g.Parts[$k].Y + $imgs[$k].Height) }
    $b = New-Object Drawing.Bitmap -ArgumentList ([int]$w), ([int]$h)
    $gr = [Drawing.Graphics]::FromImage($b); $gr.CompositingMode = 'SourceCopy'
    for ($k = 0; $k -lt $g.Parts.Count; $k++) {
        $p = $g.Parts[$k]; $gr.DrawImage($imgs[$k], $p.X, $p.Y, $imgs[$k].Width, $imgs[$k].Height)
        $pieces[$g.Name] += @(@{ Key = $keyOf[$p.N]; X = $p.X; Y = $p.Y; W = $imgs[$k].Width; H = $imgs[$k].Height })
        $imgs[$k].Dispose()
    }
    $gr.Dispose(); $b.Save("$artSrc\$($g.Name).png", [Drawing.Imaging.ImageFormat]::Png); $b.Dispose()
}
foreach ($r in $cat | Where-Object Category -eq 'art') {
    if ($skip[[int]$r.N]) { continue }
    Copy-Item "$dump\$($r.Key).png" $artSrc
}
$textSrc = Join-Path $work 'text_src'; New-Item -ItemType Directory $textSrc | Out-Null
foreach ($r in $cat | Where-Object Category -eq 'text') { Copy-Item "$dump\$($r.Key).png" $textSrc }

$up = Join-Path $PSScriptRoot 'upscale_textures.ps1'
& $up -Src $artSrc -Out "$work\art_photo" -Model realesrgan-x4plus 2>$null | Select-Object -Last 1
& $up -Src $artSrc -Out "$work\art_illus" -Model realesrgan-x4plus-anime 2>$null | Select-Object -Last 1
& $up -Src $textSrc -Out "$work\text_illus" -Model realesrgan-x4plus-anime 2>$null | Select-Object -Last 1

function Read-Px([string]$path) { $b = [Drawing.Bitmap]::FromFile($path); $px = [ImageOps]::Pixels($b); $b.Dispose(); return ,$px }
$art = 0
foreach ($f in Get-ChildItem $artSrc -Filter *.png) {
    $o = [Drawing.Bitmap]::FromFile($f.FullName)
    $sb = [ImageOps]::Bicubic($o, $o.Width * 4, $o.Height * 4); $o.Dispose()
    $w = $sb.Width; $h = $sb.Height; $smooth = [ImageOps]::Pixels($sb); $sb.Dispose()
    $photo = Read-Px "$work\art_photo\$($f.Name)"; $illus = Read-Px "$work\art_illus\$($f.Name)"
    $px = [ImageOps]::Blend(@($photo, $illus, $smooth), [double[]]@(0.5, 0.25, 0.25))
    $name = $f.BaseName
    if ($pieces.ContainsKey($name)) {
        $whole = [ImageOps]::FromPixels($px, $w, $h)
        foreach ($p in $pieces[$name]) {
            $c = $whole.Clone((New-Object Drawing.Rectangle -ArgumentList ($p.X * 4), ($p.Y * 4), ($p.W * 4), ($p.H * 4)), [Drawing.Imaging.PixelFormat]::Format32bppArgb)
            $c.Save("$out\$($p.Key).png", [Drawing.Imaging.ImageFormat]::Png); $c.Dispose(); $art++
        }
        $whole.Dispose()
    } else { Save-Pixels $px $w $h "$out\$name.png"; $art++ }
}
"drawings: $art textures"

# --- Fonts, icons, logos: crisp outlines; signs: half illustration AI; UI: smooth.
$counts = @{}
foreach ($r in $cat | Where-Object { $_.Category -in 'font', 'icon', 'logo', 'text', 'ui' }) {
    $s = Smooth4 $r.Key
    switch ($r.Category) {
        { $_ -in 'font', 'icon', 'logo' } {
            [ImageOps]::CrispAlpha($s.Px, 0.3, 0.7)
            $amount = if ($r.Category -eq 'font') { 0.5 } else { 0.8 }
            $px = [ImageOps]::Unsharp($s.Px, $s.W, $s.H, 2, $amount)
        }
        'text' { $px = [ImageOps]::Blend(@((Read-Px "$work\text_illus\$($r.Key).png"), $s.Px), [double[]]@(0.5, 0.5)) }
        'ui' { $px = $s.Px }
    }
    Save-Pixels $px $s.W $s.H "$out\$($r.Key).png"
    $counts[$r.Category]++
}
$counts.GetEnumerator() | Sort-Object Name | ForEach-Object { "$($_.Name): $($_.Value) textures" }

# --- Drawings restored by hand.
foreach ($f in Get-ChildItem (Join-Path $Root 'tiger_redraw') -Filter '000000*.png') { Copy-Item $f.FullName $out -Force; "hand-restored: $($f.Name)" }
"pack: $((Get-ChildItem $out -Filter *.png).Count) textures in $out"

# --- Left to the game: textures an HD copy cannot improve and can only harm.
# Bars, glows and gradients (ui) are only ever stretched, so the GPU's own
# smoothing already shows them perfectly, and a 4x copy's edges break the
# fades the game draws from them (the song list's selection bar); nearly flat
# surfaces gain nothing; and soft textures where the photo model invents
# smudges are listed by number.
$keep = @(388, 557)  # the grey band behind headings like SORTING BY DIFFICULTY; the main menu selection bar
$detail = @{}; Import-Csv (Join-Path $sort 'detail.csv') | ForEach-Object { $detail[[int]$_.N] = [double]$_.Detail }
$left = 0
foreach ($r in $cat) {
    $n = [int]$r.N
    if ($r.Category -eq 'ui' -or $keep -contains $n -or ($r.Category -eq 'surface' -and $detail.ContainsKey($n) -and $detail[$n] -lt 2)) {
        Remove-Item -ErrorAction SilentlyContinue (Join-Path $out "$($r.Key).png"); $left++
    }
}
"left to the game: $left textures; pack: $((Get-ChildItem $out -Filter *.png).Count) textures"
