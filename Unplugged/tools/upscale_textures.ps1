param([string]$Src = (Join-Path $PSScriptRoot '..\texture_dump'),
      [string]$Out = (Join-Path $PSScriptRoot '..\texture_hd'),
      [string]$Model = 'realesrgan-x4plus',
      # realesrgan-ncnn-vulkan from github.com/xinntao/Real-ESRGAN/releases
      [string]$Exe = (Join-Path $PSScriptRoot '..\..\tools\realesrgan\app\realesrgan-ncnn-vulkan.exe'))
# Upscales every dumped texture 4x with Real-ESRGAN. Each texture is first laid
# out 3x3 (wrapped), so a texture that tiles keeps matching edges, and the
# middle is cut out again afterwards.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$work = Join-Path $env:TEMP 'unplugged_upscale'
$padded = Join-Path $work 'padded'; $big = Join-Path $work 'big'
foreach ($d in $padded, $big, $Out) { New-Item -ItemType Directory -Force $d | Out-Null }
Get-ChildItem $padded, $big -File | Remove-Item -Force -Confirm:$false

$files = Get-ChildItem $Src -Filter *.png
# Whether a texture continues across its edges along an axis: the average
# difference between its first and last column (or row) is close to that
# between neighbouring columns. Such a texture tiles and is padded with
# copies of itself; any other is padded by repeating its edge pixels.
function Test-Wraps([Drawing.Bitmap]$bm, [bool]$horizontal) {
    $n = if ($horizontal) { $bm.Height } else { $bm.Width }
    $last = if ($horizontal) { $bm.Width - 1 } else { $bm.Height - 1 }
    if ($last -lt 2) { return $false }
    $across = 0.0; $inside = 0.0
    for ($k = 0; $k -lt $n; $k++) {
        if ($horizontal) { $a = $bm.GetPixel(0, $k); $b = $bm.GetPixel($last, $k); $c = $bm.GetPixel(1, $k) }
        else { $a = $bm.GetPixel($k, 0); $b = $bm.GetPixel($k, $last); $c = $bm.GetPixel($k, 1) }
        $across += [math]::Abs($a.R - $b.R) + [math]::Abs($a.G - $b.G) + [math]::Abs($a.B - $b.B) + [math]::Abs($a.A - $b.A)
        $inside += [math]::Abs($a.R - $c.R) + [math]::Abs($a.G - $c.G) + [math]::Abs($a.B - $c.B) + [math]::Abs($a.A - $c.A)
    }
    return $across -le [math]::Max($inside * 2.0, 4.0 * $n)
}
foreach ($f in $files) {
    $i = [Drawing.Bitmap]::FromFile($f.FullName)
    $w = $i.Width; $h = $i.Height
    $wrapX = Test-Wraps $i $true; $wrapY = Test-Wraps $i $false
    $b = New-Object Drawing.Bitmap ($w * 3), ($h * 3), ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($b)
    $g.CompositingMode = 'SourceCopy'
    $g.InterpolationMode = 'NearestNeighbor'
    $g.PixelOffsetMode = 'Half'
    for ($ty = 0; $ty -lt 3; $ty++) {
        for ($tx = 0; $tx -lt 3; $tx++) {
            # Source columns and rows for this cell: the whole texture when it
            # wraps (or for the middle), else its edge line stretched out.
            if ($tx -eq 1 -or $wrapX) { $sx = 0; $sw = $w } elseif ($tx -eq 0) { $sx = 0; $sw = 1 } else { $sx = $w - 1; $sw = 1 }
            if ($ty -eq 1 -or $wrapY) { $sy = 0; $sh = $h } elseif ($ty -eq 0) { $sy = 0; $sh = 1 } else { $sy = $h - 1; $sh = 1 }
            $g.DrawImage($i, (New-Object Drawing.Rectangle ($tx * $w), ($ty * $h), $w, $h),
                (New-Object Drawing.Rectangle $sx, $sy, $sw, $sh), [Drawing.GraphicsUnit]::Pixel)
        }
    }
    $g.Dispose(); $b.Save((Join-Path $padded $f.Name), [Drawing.Imaging.ImageFormat]::Png); $b.Dispose(); $i.Dispose()
}
# Its progress goes to stderr, which a caller's error handling would take for
# a failure.
$ErrorActionPreference = 'Continue'
& $Exe -i $padded -o $big -n $Model -s 4 -f png 2>$null | Out-Null
$ErrorActionPreference = 'Stop'
$done = 0
foreach ($f in $files) {
    $up = Join-Path $big $f.Name
    if (-not (Test-Path $up)) { "missing $($f.Name)"; continue }
    $i = [Drawing.Image]::FromFile($up)
    $w = [int]($i.Width / 3); $h = [int]($i.Height / 3)
    $b = New-Object Drawing.Bitmap $w, $h, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($b)
    $g.CompositingMode = 'SourceCopy'
    $g.DrawImage($i, (New-Object Drawing.Rectangle 0, 0, $w, $h), (New-Object Drawing.Rectangle $w, $h, $w, $h), [Drawing.GraphicsUnit]::Pixel)
    $g.Dispose(); $b.Save((Join-Path $Out $f.Name), [Drawing.Imaging.ImageFormat]::Png); $b.Dispose(); $i.Dispose()
    $done++
}
"[options]`r`nversion = 1`r`nhash = xxh64`r`nignoreAddress = true`r`n" | Out-File -Encoding ascii (Join-Path $Out 'textures.ini')
"upscaled $done of $($files.Count) into $Out"

