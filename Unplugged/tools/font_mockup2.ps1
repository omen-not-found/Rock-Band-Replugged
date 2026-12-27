# Mockups for the heading font (B) and the slab-serif font (D): the game's
# own words set in each candidate, on the game's header strip, with the
# original heading at the top for comparison.
Add-Type -AssemblyName System.Drawing, PresentationCore, WindowsBase
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs'), (Join-Path $PSScriptRoot 'TextWpf.cs') -ReferencedAssemblies System.Drawing, PresentationCore, WindowsBase, System.Xaml
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$fonts = Join-Path $root '..\tools\fonts\google'
$shot = [Drawing.Image]::FromFile((Join-Path $root 'shots_pkfont6\frame_1700.png'))

function Sheet($title, $candidates, $lines, $out, [double]$size) {
    $w = 1500; $panel = 70 + $lines.Count * ($size * 1.25)
    $bmp = New-Object Drawing.Bitmap -ArgumentList $w, ([int](190 + $candidates.Count * $panel))
    $g = [Drawing.Graphics]::FromImage($bmp); $g.Clear([Drawing.Color]::FromArgb(18, 18, 24))
    $label = New-Object Drawing.Font -ArgumentList 'Segoe UI', 15, ([Drawing.FontStyle]::Bold)
    # The game's current heading, for reference.
    $g.DrawImage($shot, (New-Object Drawing.Rectangle -ArgumentList 0, 30, $w, 150), (New-Object Drawing.Rectangle -ArgumentList 0, 0, 1920, 190), [Drawing.GraphicsUnit]::Pixel)
    $g.DrawString("$title  -  the game now (top)", $label, [Drawing.Brushes]::Yellow, 8, 4)
    for ($k = 0; $k -lt $candidates.Count; $k++) {
        $y = 190 + $k * $panel
        # Each panel on a strip of the game's own header background.
        $g.DrawImage($shot, (New-Object Drawing.Rectangle -ArgumentList 0, $y, $w, ([int]$panel - 6)), (New-Object Drawing.Rectangle -ArgumentList 300, 150, 1600, 90), [Drawing.GraphicsUnit]::Pixel)
        $g.FillRectangle((New-Object Drawing.SolidBrush -ArgumentList ([Drawing.Color]::FromArgb(150, 0, 0, 0))), 0, $y, $w, [int]$panel - 6)
        $g.DrawString($candidates[$k].Name, $label, [Drawing.Brushes]::Yellow, 10, $y + 6)
        $ly = $y + 40
        foreach ($line in $lines) {
            $t = [TextWpf]::Render($line, $candidates[$k].File, $size, [uint32]4294967295, 3)
            $tb = [ImageOps]::FromPixels($t.Pixels, $t.W, $t.H)
            $g.DrawImage($tb, 20, [int]$ly); $tb.Dispose()
            $ly += $size * 1.25
        }
    }
    $g.Dispose(); $bmp.Save($out, [Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose(); $out
}

$headings = @(
    @{ Name = 'New Rocker'; File = "$fonts\NewRocker-Regular.ttf" },
    @{ Name = 'Pirata One'; File = "$fonts\PirataOne-Regular.ttf" },
    @{ Name = 'Metal Mania'; File = "$fonts\MetalMania-Regular.ttf" },
    @{ Name = 'Grenze Gotisch'; File = "$fonts\GrenzeGotisch-Variable.ttf" }
)
Sheet 'B: headings' $headings @('SELECT SONG    CHOOSE DIFFICULTY', 'QUICKPLAY    TOUR    OPTIONS') (Join-Path $root 'texture_sort\compare\mockup_headings.png') 64

$slabs = @(
    @{ Name = 'Courier Prime Bold'; File = "$fonts\CourierPrime-Bold.ttf" },
    @{ Name = 'Special Elite'; File = "$fonts\SpecialElite-Regular.ttf" },
    @{ Name = 'Zilla Slab Bold'; File = "$fonts\ZillaSlab-Bold.ttf" },
    @{ Name = 'Roboto Slab'; File = "$fonts\RobotoSlab-Variable.ttf" }
)
Sheet 'D: slab serif' $slabs @('Song Complete!  Score 125,430  Streak 48', 'Chicago - The Doll House - Tonight 9 PM') (Join-Path $root 'texture_sort\compare\mockup_slab.png') 48
$shot.Dispose()
