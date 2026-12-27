param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path)
# Fresh stars in the atlases that carry them: the gold score star and the
# star badge, pasted over the old ones in the pack's image of each atlas
# (texture_final\<key>.png, whatever its scale).
Add-Type -AssemblyName System.Drawing, PresentationCore, WindowsBase
Add-Type -Path (Join-Path $PSScriptRoot 'IconDraw.cs') -ReferencedAssemblies PresentationCore, WindowsBase, System.Xaml, System.Core
$cat = Import-Csv (Join-Path $Root 'texture_sort\categories.csv')
$tmp = Join-Path $env:TEMP 'unplugged_stars'; New-Item -ItemType Directory -Force $tmp | Out-Null
# Atlas N: box number -> gold or badge (boxes from texture_sort\fonts\atlas<N>.csv).
$jobs = @{ 351 = @{ 6 = $true; 8 = $false }; 552 = @{ 22 = $true; 23 = $false } }
foreach ($n in $jobs.Keys) {
    $r = $cat | Where-Object { [int]$_.N -eq $n }
    $file = Join-Path $Root "texture_final\$($r.Key).png"
    $boxes = @(Import-Csv (Join-Path $Root "texture_sort\fonts\atlas$n.csv"))
    $src = [Drawing.Bitmap]::FromFile($file); $img = New-Object Drawing.Bitmap -ArgumentList $src; $src.Dispose()
    $k = $img.Width / [double]$r.W
    $g = [Drawing.Graphics]::FromImage($img); $g.InterpolationMode = 'HighQualityBicubic'
    foreach ($box in $jobs[$n].Keys) {
        $b = $boxes[$box]
        $size = [math]::Max([double]$b.W, [double]$b.H)
        $png = Join-Path $tmp "star_${n}_$box.png"
        [IconDraw]::Star($png, $size, $jobs[$n][$box], [int][math]::Round($k))
        $g.CompositingMode = 'SourceCopy'
        $g.FillRectangle((New-Object Drawing.SolidBrush ([Drawing.Color]::Transparent)), [single](([double]$b.X - 0.5) * $k), [single](([double]$b.Y - 0.5) * $k), [single](($size + 1) * $k), [single](($size + 1) * $k))
        $g.CompositingMode = 'SourceOver'
        $s = [Drawing.Image]::FromFile($png)
        $g.DrawImage($s, [single]([double]$b.X * $k), [single]([double]$b.Y * $k), [single]($size * $k), [single]($size * $k)); $s.Dispose()
    }
    $g.Dispose(); $img.Save($file, [Drawing.Imaging.ImageFormat]::Png); $img.Dispose()
    "atlas $n x$k : stars redrawn"
}
