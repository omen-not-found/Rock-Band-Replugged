param([string]$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path,
      [string]$Out = (Join-Path $PSScriptRoot '..\..\release\Rockband_Replugged'))
# A portable copy of the game, for this PC or a Steam Deck (through Proton):
#   Rockband_Replugged.exe and its libraries, fonts\
#   game\      EBOOT.ELF, disc.iso and ms0\ (the saves), from the player's own game\
#   userdata\  settings.ini and textures\ULUS10418\ (the HD pack)
# A userdata folder beside the program is what makes it portable
# (PortableKit's install::portable_directory()). The player's own files go in;
# this copy is theirs and is not for sharing.
$bin = Join-Path $Root 'out\bin'
New-Item -ItemType Directory -Force $Out, "$Out\fonts", "$Out\game", "$Out\userdata\textures" | Out-Null

# The program.
foreach ($f in Get-ChildItem $bin -File | Where-Object { $_.Extension -ne '.pdb' }) { Copy-Item -Force $f.FullName $Out }
Copy-Item -Force "$bin\fonts\*" "$Out\fonts\"
# The Visual C++ runtime beside the program (app-local, as Microsoft's redist
# terms allow): a PC without the VC++ Redistributable installed otherwise
# refuses to start the game with "VCRUNTIME140.dll was not found".
$crt = Get-ChildItem "${env:ProgramFiles(x86)}\Microsoft Visual Studio\*\*\VC\Redist\MSVC\*\x64\Microsoft.VC14*.CRT" -Directory -ErrorAction SilentlyContinue |
    Sort-Object FullName | Select-Object -Last 1
if (-not $crt) { throw 'Visual C++ runtime (VC\Redist\MSVC\...\x64\Microsoft.VC14x.CRT) not found' }
foreach ($dll in 'msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll') { Copy-Item -Force (Join-Path $crt.FullName $dll) $Out }
Copy-Item -Force (Join-Path $Root 'assets\fonts\*.txt') "$Out\fonts\" -ErrorAction SilentlyContinue

# The game and its saves: the disc image only when missing or changed (1.3 GB).
$game = Join-Path $Root 'game'
Copy-Item -Force "$game\EBOOT.ELF" "$Out\game\"
$iso = Get-Item "$game\disc.iso"; $have = Get-Item "$Out\game\disc.iso" -ErrorAction SilentlyContinue
if (-not $have -or $have.Length -ne $iso.Length -or $have.LastWriteTime -ne $iso.LastWriteTime) { Copy-Item -Force $iso.FullName "$Out\game\" }
robocopy "$game\ms0" "$Out\game\ms0" /E /XD .backup /NFL /NDL /NJH /NJS /NP | Out-Null

# The HD pack, fresh.
$pack = "$Out\userdata\textures\ULUS10418"
if (Test-Path $pack) { Remove-Item -Recurse -Force $pack -Confirm:$false }
Copy-Item -Recurse (Join-Path $Root 'texture_final') $pack

# Settings: the player's, made to suit any screen (full screen, sharpness
# from the screen's size); kept when this copy already has its own.
$settings = "$Out\userdata\settings.ini"
if (-not (Test-Path $settings)) {
    $mine = Join-Path $env:APPDATA 'Unplugged\Unplugged\settings.ini'
    $lines = if (Test-Path $mine) { Get-Content $mine } else { @() }
    $lines = $lines | Where-Object { $_ -notmatch '^(disc_image|video\.fullscreen|video\.internal_scale|video\.texture_pack|video\.texture_pack_folder|ui\.last_folder)=' }
    $lines += 'video.fullscreen=1', 'video.internal_scale=auto', 'video.texture_pack=1'
    $lines | Set-Content -Encoding utf8 $settings
}

Copy-Item -Force (Join-Path $PSScriptRoot 'package_README.txt') "$Out\README.txt"
"{0}: {1:N0} MB" -f $Out, ((Get-ChildItem $Out -Recurse -File | Measure-Object Length -Sum).Sum / 1MB)
