# All-in-one device: Boot Manager + DOOM + Media Player on one ESP32-S3 (16 MB flash)
#
#   .\allinone.ps1 build                 build everything
#   .\allinone.ps1 build boot|doom|player|games|station|retro|wolf3d   build one part
#   .\allinone.ps1 flash COM5            flash everything (incl. MIDI SoundFont, first time)
#   .\allinone.ps1 flash COM5 boot|doom|player|games|station|retro|wolf3d|soundfont   flash only one part (fast)
#   (2026-12 the flash layout changed: after that update, flash EVERYTHING once)
#   .\allinone.ps1 build cam   /   .\allinone.ps1 flash COM7 cam     the second board (ESP32-S3-CAM)
param([string]$Action = "build", [string]$Arg1 = "", [string]$Arg2 = "")

$ErrorActionPreference = "Stop"
$venv = "$env:USERPROFILE\.espressif\python_env\idf5.3_py3.12_env\Scripts"
$env:IDF_PYTHON_ENV_PATH = Split-Path $venv
$env:PATH = "$venv;$env:PATH"
# a newer CMake installed on the PC (4.x) makes ESP-IDF's setup stop: hide it, ESP-IDF brings its own
$env:PATH = ($env:PATH -split ';' | Where-Object { $_ -notmatch 'CMake.bin' }) -join ';'
. "$env:USERPROFILE\esp\esp-idf\export.ps1" | Out-Null
$ErrorActionPreference = "Continue"

$root   = $PSScriptRoot
$boot   = "$root\bootmenu"
$doom   = "$env:USERPROFILE\esp\doom\retro-go"
$player = "$env:USERPROFILE\esp\music"
$games  = "$root\games"
$station = "$root\station"
$cam    = "$env:USERPROFILE\esp\camboard"   # the second board (ESP32-S3-CAM)
$wolf   = "$root\wolf3d"
# the lighter SoundFont (made by music\soundfont\make_small_sf2.py from TimGM6mb.sf2)
$sf2    = "$player\soundfont\TimGM6mb_small.sf2"

function Build-Boot   { idf.py -C $boot build; if ($LASTEXITCODE) { exit 1 } }
function Build-Games  { idf.py -C $games build; if ($LASTEXITCODE) { exit 1 } }
function Build-Station { python "$station\make_codepack.py"; idf.py -C $station build; if ($LASTEXITCODE) { exit 1 } }
function Build-Player { idf.py -C $player build; if ($LASTEXITCODE) { exit 1 } }
function Build-Cam    { idf.py -C $cam build; if ($LASTEXITCODE) { exit 1 } }
function Build-Doom   { Push-Location $doom; python rg_tool.py --target esp32-s3-doom build prboom-go; $c = $LASTEXITCODE; Pop-Location; if ($c) { exit 1 } }
# the Retro Games players: retro-core (NES, Game Boy, Master System, Game Gear, PC Engine, SNES, Lynx...) + gwenesis (Mega Drive)
function Build-Retro  { Push-Location $doom; python rg_tool.py --target esp32-s3-doom build retro-core gwenesis; $c = $LASTEXITCODE; Pop-Location; if ($c) { exit 1 } }
function Build-Wolf   { idf.py -C $wolf build; if ($LASTEXITCODE) { exit 1 } }
function Build-Sf2    { if (!(Test-Path $sf2)) { python "$player\soundfont\make_small_sf2.py" "$player\soundfont\TimGM6mb.sf2" $sf2 } }

$parts = @{
    "boot"   = @("0x0", "$boot\build\bootloader\bootloader.bin",
                 "0x8000", "$boot\build\partition_table\partition-table.bin",
                 "0x10000", "$boot\build\bootmenu.bin")
    # (the "launcher" slot 0x110000 now holds the Station's source-code pack, see "station")
    "doom"   = @("0x290000", "$doom\prboom-go\build\prboom-go.bin")
    "player" = @("0x390000", "$player\build\music_player.bin")
    "soundfont" = @("0x550000", $sf2)
    "games"  = @("0x9F0000", "$games\build\games.bin")
    "retro"  = @("0xC90000", "$doom\retro-core\build\retro-core.bin", "0xDA0000", "$doom\gwenesis\build\gwenesis.bin")
    "wolf3d" = @("0xEB0000", "$wolf\build\wolf3d.bin")
    # the emoji pictures (common\emoji\emoji.bin) live at the end of that slot: 0x1F0000 (up to 640 KB)
    "station" = @("0xAF0000", "$station\build\station.bin", "0x110000", "$station\main\codepack.bin", "0x1F0000", "$root\common\emoji\emoji.bin")
    "emoji"  = @("0x1F0000", "$root\common\emoji\emoji.bin")
    # the ESP32-S3-CAM board, on its OWN port:  .\allinone.ps1 flash COM7 cam
    "cam"    = @("0x0", "$cam\build\bootloader\bootloader.bin",
                 "0x8000", "$cam\build\partition_table\partition-table.bin",
                 "0x10000", "$cam\build\camboard.bin")
}

if ($Action -eq "build") {
    if ($Arg1 -eq "" -or $Arg1 -eq "boot")   { Build-Boot }
    if ($Arg1 -eq "" -or $Arg1 -eq "doom")   { Build-Doom }
    if ($Arg1 -eq "" -or $Arg1 -eq "player") { Build-Player }
    if ($Arg1 -eq "" -or $Arg1 -eq "games")  { Build-Games }
    if ($Arg1 -eq "" -or $Arg1 -eq "station") { Build-Station }
    if ($Arg1 -eq "" -or $Arg1 -eq "retro")  { Build-Retro }
    if ($Arg1 -eq "" -or $Arg1 -eq "wolf3d") { Build-Wolf }
    if ($Arg1 -eq "" -or $Arg1 -eq "soundfont") { Build-Sf2 }
    if ($Arg1 -eq "cam") { Build-Cam }
    exit 0
}

if ($Action -eq "flash") {
    $port = $Arg1
    $what = $Arg2
    $args = @()
    if ($what -eq "cam" -and $port -eq "COM5") { Write-Host "COM5 is the main board - the cam firmware goes on the ESP32-S3-CAM's port"; exit 1 }
    if ($what -eq "") {
        # everything, including OTA data (resets "next boot" to the Boot Manager) and the SoundFont
        Build-Sf2
        $args += $parts["boot"] + @("0xD000", "$boot\build\ota_data_initial.bin") + $parts["doom"] + $parts["player"] + $parts["games"] + $parts["station"]
        $args += $parts["soundfont"] + $parts["retro"]
        if (Test-Path "$wolf\build\wolf3d.bin") { $args += $parts["wolf3d"] }
    } else {
        $args += $parts[$what]
    }
    python -m esptool --chip esp32s3 -p $port -b 921600 write_flash --flash_mode keep --flash_freq keep --flash_size keep @args
    exit $LASTEXITCODE
}
Write-Host "Unknown action $Action"
