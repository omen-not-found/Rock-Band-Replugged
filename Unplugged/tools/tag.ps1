param([string]$Text = 'PC EDITION', [string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path)
# A graffiti tag over the lower right of the Rock Band logos (title screen
# and main menu): marker font, white fill, thick black outline, red spray
# shadow, tilted; drawn on the sharpened logo (texture_logo_hd\<name>_preview.png)
# and cut back into its textures in texture_extras\.
Add-Type -AssemblyName System.Drawing, PresentationCore, WindowsBase
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs'), (Join-Path $PSScriptRoot 'TextWpf.cs') -ReferencedAssemblies System.Drawing, PresentationCore, WindowsBase, System.Xaml
$out = Join-Path $Root 'texture_extras'; New-Item -ItemType Directory -Force $out | Out-Null
$font = (Join-Path $Root '..\tools\fonts\google\PermanentMarker-Regular.ttf')

# $Pieces: key, x, y, w, h in pixels of the preview.
function Tag([string]$Name, [int]$Size, [double]$Right, [double]$Bottom, [object[]]$Pieces) {
    $logo = [Drawing.Bitmap]::FromFile((Join-Path $Root "texture_logo_hd\${Name}_preview.png"))
    $canvas = New-Object Drawing.Bitmap -ArgumentList $logo
    $logo.Dispose()
    $k = $Size / 74.0
    $fill = [TextWpf]::Render($Text, $font, $Size, [uint32]4294967295, 0)
    $line = [TextWpf]::Render($Text, $font, $Size, [uint32]4278190080, [int][math]::Round(9 * $k))
    $shad = [TextWpf]::Render($Text, $font, $Size, [uint32]4291960847, [int][math]::Round(12 * $k))
    $g = [Drawing.Graphics]::FromImage($canvas)
    $g.SmoothingMode = 'AntiAlias'; $g.InterpolationMode = 'HighQualityBicubic'
    # Lower right of the logo, tilted up a little.
    $cx = $canvas.Width - $line.W / 2 - $Right; $cy = $canvas.Height - $line.H / 2 - $Bottom
    $g.TranslateTransform([single]$cx, [single]$cy); $g.RotateTransform(-9)
    $d = 10 * $k
    foreach ($l in @(@($shad, $d, $d), @($line, 0, 0), @($fill, 0, 0))) {
        $img = $l[0]; $b = [ImageOps]::FromPixels($img.Pixels, $img.W, $img.H)
        $g.DrawImage($b, [single](-$img.W / 2 + $l[1]), [single](-$img.H / 2 + $l[2]), [single]$img.W, [single]$img.H); $b.Dispose()
    }
    $g.Dispose()
    $canvas.Save((Join-Path $out "${Name}_tagged_preview.png"), [Drawing.Imaging.ImageFormat]::Png)
    foreach ($p in $Pieces) {
        $c = $canvas.Clone((New-Object Drawing.Rectangle -ArgumentList $p[1], $p[2], $p[3], $p[4]), [Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $c.Save((Join-Path $out "$($p[0]).png"), [Drawing.Imaging.ImageFormat]::Png); $c.Dispose()
    }
    $canvas.Dispose(); "tagged $Name"
}

$cat = Import-Csv (Join-Path $Root 'texture_sort\categories.csv')
$keyOf = @{}; foreach ($r in $cat) { $keyOf[[int]$r.N] = $r.Key }
# Title screen: two textures side by side, 1024 and 256 wide at 4x.
Tag 'title' 74 70 46 @(@($keyOf[488], 0, 0, 1024, 512), @($keyOf[390], 1024, 0, 256, 512))
# Main menu: three overlapping pieces (texels x4, as logo_hd.ps1 joined them);
# the tag sits in the last one.
Tag 'menu' 36 10 20 @(@('00000000febcc3b916106ee8', 0, 0, 256, 256), @('0000000075a279d0b33b6fab', 256, 64, 128, 256),
                      @('00000000f9cf2d033513a0c5', 384, 84, 256, 256))
