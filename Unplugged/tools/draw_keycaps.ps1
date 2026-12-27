param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path, [int]$Scale = 8)
# Keycap legends and keycaps.ini for the framework's keycap prompts: the
# button atlas (340) is drawn while the game runs with the keys bound to each
# button, as the player's keyboard layout names them. Writes
# texture_icons\keycaps\<name>.png and texture_icons\keycaps.ini.
Add-Type -AssemblyName System.Drawing, PresentationCore, WindowsBase
Add-Type -Path (Join-Path $PSScriptRoot 'IconDraw.cs') -ReferencedAssemblies PresentationCore, WindowsBase, System.Xaml, System.Core
[IconDraw]::LabelFont = (Join-Path $Root '..\tools\fonts\texgyre\x\qag2_501otf\texgyreadventor-bold.otf')
$cat = Import-Csv (Join-Path $Root 'texture_sort\categories.csv')
$keyOf = @{}; foreach ($r in $cat) { $keyOf[[int]$r.N] = $r.Key }
$out = Join-Path $Root 'texture_icons\keycaps'
if (Test-Path $out) { Remove-Item -Recurse -Force $out -Confirm:$false }
New-Item -ItemType Directory -Path $out | Out-Null

# The file name TexturePack::keycap_file_name() gives a key's name.
function FileName([string]$name) {
    $sb = New-Object Text.StringBuilder
    foreach ($b in [Text.Encoding]::UTF8.GetBytes($name)) {
        $c = [char]$b
        if ($b -lt 0x80 -and [char]::IsLetterOrDigit($c)) { [void]$sb.Append($c) }
        elseif ($b -eq 0x20) { [void]$sb.Append('_') }
        else { [void]$sb.Append(('x{0:X2}' -f $b)) }
    }
    $sb.ToString() + '.png'
}

# Key name (as SDL or the bindings name it) -> what the key shows.
$legends = [ordered]@{}
foreach ($c in [char[]]'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789') { $legends["$c"] = "$c" }
foreach ($c in [char[]]'&"''()-_=+^$*!:;,./?<>[]{}\|`~#@%') { $legends["$c"] = "$c" }
# Accented letters and the other keys of European layouts (AZERTY, QWERTZ),
# as code points: Windows PowerShell reads this file as ANSI.
foreach ($code in 0xC9, 0xC8, 0xC7, 0xC0, 0xD9, 0xCA, 0xC2, 0xD4, 0xCE, 0xDB, 0xCB, 0xCF, 0xDC, 0xD6, 0xC4, 0xDF, 0xD1,
                  0xA7, 0xB2, 0xB5, 0xA3, 0xB0, 0xA8, 0xA4) {
    $c = [string][char]$code
    $legends[$c] = $c.ToUpper(); $legends[$c.ToLower()] = $c.ToUpper()
}
for ($i = 1; $i -le 12; $i++) { $legends["F$i"] = "F$i" }
for ($i = 0; $i -le 9; $i++) { $legends["Keypad $i"] = "$i" }
$special = [ordered]@{
    'Space' = 'space'; 'Return' = 'ENTER'; 'Keypad Enter' = 'ENTER'; 'Escape' = 'ESC'; 'Backspace' = 'BACK'
    'Tab' = 'TAB'; 'CapsLock' = 'CAPS'; 'Left Shift' = 'SHIFT'; 'Right Shift' = 'SHIFT'
    'Left Ctrl' = 'CTRL'; 'Right Ctrl' = 'CTRL'; 'Left Alt' = 'ALT'; 'Right Alt' = 'ALT GR'
    'Left GUI' = 'WIN'; 'Right GUI' = 'WIN'; 'Menu' = 'MENU'; 'Delete' = 'DEL'; 'Insert' = 'INS'
    'Home' = 'HOME'; 'End' = 'END'; 'PageUp' = 'PG UP'; 'PageDown' = 'PG DN'
    'Up' = 'up'; 'Down' = 'down'; 'Left' = 'left'; 'Right' = 'right'
    'Keypad +' = '+'; 'Keypad -' = '-'; 'Keypad *' = '*'; 'Keypad /' = '/'; 'Keypad .' = '.'
    'Mouse Left' = 'mouse_left'; 'Mouse Right' = 'mouse_right'; 'Mouse Middle' = 'mouse_middle'
    'Mouse 4' = 'M4'; 'Mouse 5' = 'M5'; 'Wheel Up' = 'wheel_up'; 'Wheel Down' = 'wheel_down'
}
foreach ($k in $special.Keys) { $legends[$k] = $special[$k] }
$drawn = @{}
foreach ($k in $legends.Keys) {
    $file = Join-Path $out (FileName $k)
    if ($drawn.ContainsKey($file)) { continue }
    [IconDraw]::Legend($file, $legends[$k], $Scale); $drawn[$file] = $true
}

# The atlas and where each button sits in it (texture_sort\fonts\atlas340.csv).
$names = 'start', 'dpad_up', 'dpad_down', 'cross', 'circle', 'square', 'triangle', 'dpad_left', 'dpad_right', 'r', 'l'
$boxes = @(Import-Csv (Join-Path $Root 'texture_sort\fonts\atlas340.csv'))
$ini = @('[keycaps]', "texture = $($keyOf[340])", 'size = 128x64', "scale = $Scale", 'legends = keycaps', '', '[boxes]')
for ($i = 0; $i -lt $names.Count; $i++) {
    $b = $boxes[$i]
    $ini += '{0} = {1},{2},{3},{4}' -f $names[$i], ([double]$b.X - 0.5), ([double]$b.Y - 0.5), ([double]$b.W + 1), ([double]$b.H + 1)
}
($ini -join "`r`n") + "`r`n" | Out-File -Encoding ascii (Join-Path $Root 'texture_icons\keycaps.ini')
"keycaps: $($drawn.Count) legends"
