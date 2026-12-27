param([string]$Name, [string]$Parts, [int]$Colours = 5, [int]$S = 8,
      [string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path)
# A flat-colour logo made sharp without inventing anything: its pieces joined
# (-Parts 'key@x,y;...' in texels), enlarged S times smoothly, every pixel
# snapped to the logo's own few colours, edges made crisp; cut back into
# texture_logo_hd\<key>.png at 4x (the pack's scale), plus <Name>_preview.png.
Add-Type -AssemblyName System.Drawing
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs'), (Join-Path $PSScriptRoot 'FitRedraw.cs') -ReferencedAssemblies System.Drawing
$dump = Join-Path $Root 'texture_dump'; $out = Join-Path $Root 'texture_logo_hd'
New-Item -ItemType Directory -Force $out | Out-Null
$ps = foreach ($p in $Parts -split ';') { $k, $xy = $p -split '@'; $x, $y = $xy -split ','; @{ Key = $k; X = [int]$x; Y = [int]$y; Img = [Drawing.Bitmap]::FromFile("$dump\$k.png") } }
$W = ($ps | ForEach-Object { $_.X + $_.Img.Width } | Measure-Object -Maximum).Maximum
$H = ($ps | ForEach-Object { $_.Y + $_.Img.Height } | Measure-Object -Maximum).Maximum
$j = New-Object Drawing.Bitmap -ArgumentList ([int]$W), ([int]$H)
$g = [Drawing.Graphics]::FromImage($j); foreach ($p in $ps) { $g.DrawImage($p.Img, $p.X, $p.Y, $p.Img.Width, $p.Img.Height) }; $g.Dispose()
$pal = [FitRedraw]::Palette([ImageOps]::Pixels($j), $Colours)
$big = [ImageOps]::Bicubic($j, $W * $S, $H * $S); $px = [ImageOps]::Pixels($big); $big.Dispose()
[FitRedraw]::Snap($px, $pal)
$sharp = [ImageOps]::FromPixels($px, $W * $S, $H * $S)
$four = [ImageOps]::Bicubic($sharp, $W * 4, $H * 4)
$four.Save("$out\${Name}_preview.png", [Drawing.Imaging.ImageFormat]::Png)
foreach ($p in $ps) {
    $c = $four.Clone((New-Object Drawing.Rectangle -ArgumentList ($p.X * 4), ($p.Y * 4), ($p.Img.Width * 4), ($p.Img.Height * 4)), [Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $c.Save("$out\$($p.Key).png", [Drawing.Imaging.ImageFormat]::Png); $c.Dispose(); $p.Img.Dispose()
}
$j.Save("$out\${Name}_orig.png", [Drawing.Imaging.ImageFormat]::Png)
"$Name ${W}x$H palette: " + (($pal | ForEach-Object { '{0:X6}' -f ($_ -band 0xFFFFFF) }) -join ' ')
