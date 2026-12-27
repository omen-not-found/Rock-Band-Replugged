param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path, [double]$MinIou = 0.55, [string]$Hints = '')
# -Hints: 'item=sheet:x0,y0,x1,y1;...' places those items by hand (the box
# only needs to contain the drawing); only they are fitted.
# Takes redrawn sheets (redraw_in\*.png, any layout), finds on them each
# drawing of the redraw kit (redraw_kit\layout.csv) by outline and colour,
# aligns it to the original's outline, trims it to the original's alpha and
# cuts it into the game's textures: texture_redraw\<key>.png. Writes
# texture_redraw\review.png (original | fitted, with the outline overlap) and
# fits.csv.
Add-Type -AssemblyName System.Drawing
Add-Type -Path (Join-Path $PSScriptRoot 'ImageOps.cs'), (Join-Path $PSScriptRoot 'FitRedraw.cs') -ReferencedAssemblies System.Drawing
$dump = Join-Path $Root 'texture_dump'
$out = Join-Path $Root 'texture_redraw'
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
New-Item -ItemType Directory $out | Out-Null

# Items: a joined drawing per kit file under drawings\, one per texture on the sheets.
$layout = Import-Csv (Join-Path $Root 'redraw_kit\layout.csv')
$items = New-Object System.Collections.ArrayList
foreach ($grp in $layout | Group-Object File) {
    if ($grp.Name -like 'drawings*') {
        [void]$items.Add(@{ Name = [IO.Path]::GetFileNameWithoutExtension($grp.Name); Parts = @($grp.Group | ForEach-Object { @{ Key = $_.Key; X = ([int]$_.X - 64) / 4; Y = ([int]$_.Y - 64) / 4 } }) })
    } else {
        foreach ($r in $grp.Group) { [void]$items.Add(@{ Name = $r.Key.Substring(8, 6); Parts = @(@{ Key = $r.Key; X = 0; Y = 0 }) }) }
    }
}

# Sheets.
$sheets = foreach ($f in Get-ChildItem (Join-Path $Root 'redraw_in') -Filter *.png) {
    $b = [Drawing.Bitmap]::FromFile($f.FullName); $px = [ImageOps]::Pixels($b)
    $bg = $px[2 * $b.Width + 2]
    $fg = [FitRedraw]::Foreground($px, $bg, 60)
    @{ Name = $f.BaseName; Bitmap = $b; Px = $px; W = $b.Width; H = $b.Height; Bg = $bg; Fg = $fg }
}
$blobs = New-Object System.Collections.ArrayList
for ($s = 0; $s -lt $sheets.Count; $s++) { foreach ($bl in [FitRedraw]::Blobs($sheets[$s].Fg, $sheets[$s].W, $sheets[$s].H, 3, 300, $s)) { [void]$blobs.Add($bl) } }
"$($blobs.Count) drawings found on $($sheets.Count) sheets"

# Every item against every drawing on the sheets, then each sheet drawing
# given to at most one item, best score first.
$prep = @{}
$cands = New-Object System.Collections.ArrayList
$hinted = @{}; if ($Hints) { foreach ($h in $Hints -split ';' | Where-Object { $_ }) { $hinted[($h -split '=')[0]] = $true } }
foreach ($it in $items) {
    if ($Hints -and -not $hinted[$it.Name]) { continue }
    $imgs = foreach ($p in $it.Parts) { [Drawing.Bitmap]::FromFile("$dump\$($p.Key).png") }
    $W = 0; $H = 0; for ($k = 0; $k -lt $imgs.Count; $k++) { $W = [math]::Max($W, $it.Parts[$k].X + $imgs[$k].Width); $H = [math]::Max($H, $it.Parts[$k].Y + $imgs[$k].Height) }
    $orig = New-Object Drawing.Bitmap -ArgumentList ([int]$W), ([int]$H)
    $g = [Drawing.Graphics]::FromImage($orig); $g.CompositingMode = 'SourceCopy'
    for ($k = 0; $k -lt $imgs.Count; $k++) { $g.DrawImage($imgs[$k], $it.Parts[$k].X, $it.Parts[$k].Y, $imgs[$k].Width, $imgs[$k].Height) }
    $g.Dispose()
    $op = [ImageOps]::Pixels($orig)
    $ib = [FitRedraw]::InkBox($op, $W, $H); $ix = $ib[0]; $iy = $ib[1]; $ix1 = $ib[2]; $iy1 = $ib[3]
    $iw = $ix1 - $ix + 1; $ih = $iy1 - $iy + 1
    $prep[$it.Name] = @{ It = $it; Imgs = $imgs; W = $W; H = $H; Orig = $orig; Op = $op; Ix = $ix; Iy = $iy; Iw = $iw; Ih = $ih }
    if (-not $Hints) { for ($bi = 0; $bi -lt $blobs.Count; $bi++) {
        $bl = $blobs[$bi]
        $bw = $bl.X1 - $bl.X0 + 1; $bh = $bl.Y1 - $bl.Y0 + 1
        $ra = ($bw / $bh) / ($iw / $ih); if ($ra -lt 0.7 -or $ra -gt 1.43) { continue }
        $sh = $sheets[$bl.Sheet]
        $sc = [FitRedraw]::Score($sh.Px, $sh.Fg, $sh.W, $bl.X0, $bl.Y0, $bw, $bh, $op, $W, $ix, $iy, $iw, $ih, 32, 32)
        [void]$cands.Add([pscustomobject]@{ Item = $it.Name; Blob = $bi; Score = $sc[0] })
    } }
}
$assigned = @{}; $taken = @{}
if ($Hints) {
    # Hand-placed items: the drawing is the foreground inside the box.
    $cands.Clear()
    foreach ($h in $Hints -split ';' | Where-Object { $_ }) {
        $name, $rest = $h -split '=', 2; $sheetName, $box = $rest -split ':', 2
        $v = $box -split ',' | ForEach-Object { [int]$_ }
        $s = 0; while ($sheets[$s].Name -ne $sheetName) { $s++ }
        $sh = $sheets[$s]; $bl = New-Object Blob; $bl.Sheet = $s; $bl.X0 = $v[2]; $bl.Y0 = $v[3]; $bl.X1 = $v[0]; $bl.Y1 = $v[1]
        $fb = [FitRedraw]::FgBox($sh.Fg, $sh.W, $v[0], $v[1], $v[2], $v[3]); $bl.X0 = $fb[0]; $bl.Y0 = $fb[1]; $bl.X1 = $fb[2]; $bl.Y1 = $fb[3]
        [void]$blobs.Add($bl); $assigned[$name] = $blobs.Count - 1
    }
}
foreach ($c in $cands | Sort-Object Score -Descending) {
    if ($assigned.ContainsKey($c.Item) -or $taken.ContainsKey($c.Blob) -or $c.Score -lt 0.05) { continue }
    $assigned[$c.Item] = $c.Blob; $taken[$c.Blob] = $true
}
$fits = foreach ($name in $(if ($Hints) { @($assigned.Keys) } else { $prep.Keys })) {
    $P = $prep[$name]; $it = $P.It; $imgs = $P.Imgs; $W = $P.W; $H = $P.H; $orig = $P.Orig; $op = $P.Op
    $ix = $P.Ix; $iy = $P.Iy; $iw = $P.Iw; $ih = $P.Ih
    $best = if ($assigned.ContainsKey($name)) { $blobs[$assigned[$name]] } else { $null }
    $row = [pscustomobject]@{ Item = $it.Name; Sheet = ''; Iou = 0; Corr = 0; Colour = 0; Used = $false }
    if ($best) {
        $sh = $sheets[$best.Sheet]
        $r = [FitRedraw]::Refine($sh.Px, $sh.Fg, $sh.W, $best.X0, $best.Y0, $best.X1 - $best.X0 + 1, $best.Y1 - $best.Y0 + 1, $op, $W, $ix, $iy, $iw, $ih)
        $row.Sheet = $sh.Name; $row.Iou = [math]::Round($r[4], 3)
        $q = [FitRedraw]::Score($sh.Px, $sh.Fg, $sh.W, $r[0], $r[1], $r[2], $r[3], $op, $W, $ix, $iy, $iw, $ih, 48, 48)
        $row.Corr = [math]::Round($q[2], 3); $row.Colour = [math]::Round($q[3], 3)
        # The whole texture area on the sheet, drawn at 4x.
        $kx = $r[2] / $iw; $ky = $r[3] / $ih
        $src = New-Object Drawing.RectangleF -ArgumentList ([single]($r[0] - $ix * $kx)), ([single]($r[1] - $iy * $ky)), ([single]($W * $kx)), ([single]($H * $ky))
        $fit = New-Object Drawing.Bitmap -ArgumentList ($W * 4), ($H * 4)
        $g = [Drawing.Graphics]::FromImage($fit); $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'
        $g.DrawImage($sh.Bitmap, (New-Object Drawing.RectangleF -ArgumentList 0, 0, ($W * 4), ($H * 4)), $src, [Drawing.GraphicsUnit]::Pixel); $g.Dispose()
        $fp = [ImageOps]::Pixels($fit)
        $up = [ImageOps]::Bicubic($orig, $W * 4, $H * 4); $uo = [ImageOps]::Pixels($up); $up.Dispose()
        # The original's alpha; where the redraw shows its background inside
        # the outline, the original's colour.
        [FitRedraw]::TrimToOriginal($fp, $uo, $sh.Bg)
        $fitted = [ImageOps]::FromPixels($fp, $W * 4, $H * 4)
        $row.Used = $r[4] -ge $MinIou
        if ($row.Used) {
            for ($k = 0; $k -lt $it.Parts.Count; $k++) {
                $p = $it.Parts[$k]
                $c = $fitted.Clone((New-Object Drawing.Rectangle -ArgumentList ($p.X * 4), ($p.Y * 4), ($imgs[$k].Width * 4), ($imgs[$k].Height * 4)), [Drawing.Imaging.PixelFormat]::Format32bppArgb)
                $c.Save((Join-Path $out "$($p.Key).png"), [Drawing.Imaging.ImageFormat]::Png); $c.Dispose()
            }
        }
        $fitted.Save((Join-Path $out "review_$($it.Name).png"), [Drawing.Imaging.ImageFormat]::Png); $fitted.Dispose(); $fit.Dispose()
    }
    $orig.Save((Join-Path $out "orig_$($it.Name).png"), [Drawing.Imaging.ImageFormat]::Png)
    foreach ($i in $imgs) { $i.Dispose() }; $orig.Dispose()
    $row
}
$fits | Export-Csv -NoTypeInformation (Join-Path $out 'fits.csv')
$fits | Sort-Object Iou -Descending | Format-Table -AutoSize | Out-String -Width 100
foreach ($s in $sheets) { $s.Bitmap.Dispose() }
