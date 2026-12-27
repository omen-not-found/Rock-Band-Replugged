param([string]$Name, [string]$Parts, [string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path)
# A logo from your copy, made sharper as one image: pieces joined (-Parts
# 'key@x,y;...' in texels), colour enhanced by the line-art model (keeps
# thin strokes and colours), sharpened, edges made crisp, cut back into
# texture_logo_hd\<key>.png at 4x, plus <Name>_preview.png and <Name>_orig.png.
Add-Type -AssemblyName System.Drawing
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs') -ReferencedAssemblies System.Drawing
$exe = (Join-Path $Root '..\tools\realesrgan\app\realesrgan-ncnn-vulkan.exe')
$dump = Join-Path $Root 'texture_dump'; $out = Join-Path $Root 'texture_logo_hd'
New-Item -ItemType Directory -Force $out | Out-Null
$ps = foreach ($p in $Parts -split ';') { $k, $xy = $p -split '@'; $x, $y = $xy -split ','; @{ Key = $k; X = [int]$x; Y = [int]$y; Img = [Drawing.Bitmap]::FromFile("$dump\$k.png") } }
$W = [int](($ps | ForEach-Object { $_.X + $_.Img.Width } | Measure-Object -Maximum).Maximum)
$H = [int](($ps | ForEach-Object { $_.Y + $_.Img.Height } | Measure-Object -Maximum).Maximum)
$j = New-Object Drawing.Bitmap -ArgumentList $W, $H
$g = [Drawing.Graphics]::FromImage($j); foreach ($p in $ps) { $g.DrawImage($p.Img, $p.X, $p.Y, $p.Img.Width, $p.Img.Height) }; $g.Dispose()
$j.Save("$out\${Name}_orig.png", [Drawing.Imaging.ImageFormat]::Png)
# Colour premultiplied onto black for the model; alpha scaled on its own.
$jp = [ImageOps]::Pixels($j)
$onBlack = New-Object int[] $jp.Length
for ($i = 0; $i -lt $jp.Length; $i++) { $a = (($jp[$i] -shr 24) -band 255) / 255.0; $onBlack[$i] = (255 -shl 24) -bor ([int]((($jp[$i] -shr 16) -band 255) * $a) -shl 16) -bor ([int]((($jp[$i] -shr 8) -band 255) * $a) -shl 8) -bor [int](($jp[$i] -band 255) * $a) }
([ImageOps]::FromPixels($onBlack, $W, $H)).Save("$out\${Name}_colour.png", [Drawing.Imaging.ImageFormat]::Png)
$ErrorActionPreference = 'Continue'
& $exe -i "$out\${Name}_colour.png" -o "$out\${Name}_colour4.png" -n realesr-animevideov3 -s 4 -f png 2>$null | Out-Null
$up = [Drawing.Bitmap]::FromFile("$out\${Name}_colour4.png"); $cp = [ImageOps]::Pixels($up); $up.Dispose()
$cp = [ImageOps]::Unsharp($cp, $W * 4, $H * 4, 2, 0.7)
$al = [ImageOps]::Bicubic($j, $W * 4, $H * 4); $ap = [ImageOps]::Pixels($al); $al.Dispose()
[ImageOps]::CrispAlpha($ap, 0.3, 0.6)
for ($i = 0; $i -lt $cp.Length; $i++) {
    $a = ($ap[$i] -shr 24) -band 255
    $f = if ($a -gt 0) { [math]::Min(2.0, 255.0 / [math]::Max($a, 128)) } else { 1 }
    $r = [math]::Min(255, [int]((($cp[$i] -shr 16) -band 255) * $f)); $gg = [math]::Min(255, [int]((($cp[$i] -shr 8) -band 255) * $f)); $b = [math]::Min(255, [int](($cp[$i] -band 255) * $f))
    $cp[$i] = ($a -shl 24) -bor ($r -shl 16) -bor ($gg -shl 8) -bor $b
}
$hd = [ImageOps]::FromPixels($cp, $W * 4, $H * 4)
$hd.Save("$out\${Name}_preview.png", [Drawing.Imaging.ImageFormat]::Png)
foreach ($p in $ps) {
    $c = $hd.Clone((New-Object Drawing.Rectangle -ArgumentList ($p.X * 4), ($p.Y * 4), ($p.Img.Width * 4), ($p.Img.Height * 4)), [Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $c.Save("$out\$($p.Key).png", [Drawing.Imaging.ImageFormat]::Png); $c.Dispose(); $p.Img.Dispose()
}
"$Name ${W}x$H -> $($W*4)x$($H*4)"
