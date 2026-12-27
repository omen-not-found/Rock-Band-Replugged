param([string]$Out = (Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..')).Path 'texture_sort\compare\font_mockup.png'))
# The song select screen's own text set in candidate fonts on its dark panel,
# one panel per font, with the game's current look at the top for reference.
Add-Type -AssemblyName System.Drawing
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$fonts = @(
    @('Segoe UI', 'Bold'), @('Segoe UI Semibold', 'Regular'), @('Bahnschrift', 'Bold'), @('Bahnschrift SemiBold', 'Regular'),
    @('Arial', 'Bold'), @('Verdana', 'Bold'), @('Tahoma', 'Bold'), @('Calibri', 'Bold'), @('Candara', 'Bold'), @('Corbel', 'Bold')
)
$panelW = 900; $panelH = 330; $cols = 2
$ref = [Drawing.Image]::FromFile((Join-Path $root 'shots_pknew\frame_1700.png'))
$refH = 400
$rows = [math]::Ceiling($fonts.Count / $cols)
$sheet = New-Object Drawing.Bitmap -ArgumentList ($cols * $panelW), ($refH + $rows * $panelH)
$g = [Drawing.Graphics]::FromImage($sheet)
$g.TextRenderingHint = 'AntiAliasGridFit'
$g.Clear([Drawing.Color]::FromArgb(20, 20, 26))
# Reference: the current crisp original, song list area.
$g.DrawImage($ref, (New-Object Drawing.Rectangle -ArgumentList 0, 0, ($cols * $panelW), $refH), (New-Object Drawing.Rectangle -ArgumentList 60, 260, 1800, 400), [Drawing.GraphicsUnit]::Pixel)
$label = New-Object Drawing.Font -ArgumentList 'Arial', 16, ([Drawing.FontStyle]::Bold)
$g.FillRectangle((New-Object Drawing.SolidBrush -ArgumentList ([Drawing.Color]::FromArgb(180, 0, 0, 0))), 0, 0, 420, 32)
$g.DrawString('Now: the original letters, sharpened', $label, [Drawing.Brushes]::Yellow, 8, 5)
$panel = [Drawing.Color]::FromArgb(14, 22, 30)
$grey = New-Object Drawing.SolidBrush -ArgumentList ([Drawing.Color]::FromArgb(150, 150, 160))
for ($k = 0; $k -lt $fonts.Count; $k++) {
    $name = $fonts[$k][0]; $style = [Drawing.FontStyle]$fonts[$k][1]
    $x = ($k % $cols) * $panelW; $y = $refH + [math]::Floor($k / $cols) * $panelH
    $g.FillRectangle((New-Object Drawing.SolidBrush -ArgumentList $panel), $x + 6, $y + 6, $panelW - 12, $panelH - 12)
    $g.DrawString("$name $($fonts[$k][1])".Replace(' Regular', ''), $label, [Drawing.Brushes]::Yellow, $x + 16, $y + 12)
    $big = New-Object Drawing.Font -ArgumentList $name, 44, $style, ([Drawing.GraphicsUnit]::Pixel)
    $mid = New-Object Drawing.Font -ArgumentList $name, 34, $style, ([Drawing.GraphicsUnit]::Pixel)
    $g.DrawString('SORTING BY DIFFICULTY', $mid, [Drawing.Brushes]::White, $x + 16, $y + 44)
    $g.DrawString('Song Name:', $mid, $grey, $x + 16, $y + 92)
    $g.DrawString('Message In A Bottle', $big, [Drawing.Brushes]::White, $x + 16, $y + 128)
    $g.DrawString('WARMUP  (5 SONGS)', $big, [Drawing.Brushes]::White, $x + 16, $y + 180)
    $g.DrawString('I Was Wrong   THE POLICE   ''70S HITS   0123456789', $mid, [Drawing.Brushes]::White, $x + 16, $y + 236)
    $g.DrawString('Livin'' on a Prayer   My Own Worst Enemy', $mid, [Drawing.Brushes]::White, $x + 16, $y + 276)
    $big.Dispose(); $mid.Dispose()
}
$g.Dispose(); $ref.Dispose()
$sheet.Save($Out, [Drawing.Imaging.ImageFormat]::Png); $sheet.Dispose()
$Out
