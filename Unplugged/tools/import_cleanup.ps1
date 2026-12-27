param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path)
# Takes the hand-cleaned drawings in cleanup\ (same size as given out) and cuts
# them into the game's texture files in texture_final\.
Add-Type -AssemblyName System.Drawing
$map = @{ 'tiger_orange' = '01_tiger_orange'; 'eagle_tiger' = '04_eagle_tiger'; 'gold_tiger' = '14_gold_tiger' }
$layout = Import-Csv (Join-Path $Root 'redraw_kit\layout.csv')
foreach ($f in Get-ChildItem (Join-Path $Root 'cleanup') -Filter *.png) {
    $kit = $map[$f.BaseName]; if (-not $kit) { continue }
    $img = [Drawing.Bitmap]::FromFile($f.FullName)
    foreach ($r in $layout | Where-Object { $_.File -eq "drawings\$kit.png" }) {
        $sx = $img.Width / ([int]$r.ImageW - 128); $sy = $img.Height / ([int]$r.ImageH - 128)
        $rect = New-Object Drawing.Rectangle -ArgumentList ([int](([int]$r.X - 64) * $sx)), ([int](([int]$r.Y - 64) * $sy)), ([int]([int]$r.W * $sx)), ([int]([int]$r.H * $sy))
        $c = $img.Clone($rect, [Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $c.Save((Join-Path $Root "texture_final\$($r.Key).png"), [Drawing.Imaging.ImageFormat]::Png); $c.Dispose()
    }
    $img.Dispose(); "imported $($f.Name)"
}
