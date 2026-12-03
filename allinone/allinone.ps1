# All-in-one device: Boot Manager + DOOM + Media Player on one ESP32-S3 (16 MB flash)
#
#   .\allinone.ps1 build                 build everything
#   .\allinone.ps1 build boot|doom|player   build one part
#   .\allinone.ps1 flash COM5            flash everything (incl. MIDI SoundFont, first time)
#   .\allinone.ps1 flash COM5 boot|doom|player|games|station   flash only one part (fast)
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

function Build-Boot   { idf.py -C $boot build; if ($LASTEXITCODE) { exit 1 } }
function Build-Games  { idf.py -C $games build; if ($LASTEXITCODE) { exit 1 } }
function Build-Station { python "$station\make_codepack.py"; idf.py -C $station build; if ($LASTEXITCODE) { exit 1 } }
function Build-Player { idf.py -C $player build; if ($LASTEXITCODE) { exit 1 } }
function Build-Cam    { idf.py -C $cam build; if ($LASTEXITCODE) { exit 1 } }
function Build-Doom   { Push-Location $doom; python rg_tool.py --target esp32-s3-doom build prboom-go; $c = $LASTEXITCODE; Pop-Location; if ($c) { exit 1 } }

$parts = @{
    "boot"   = @("0x0", "$boot\build\bootloader\bootloader.bin",
                 "0x8000", "$boot\build\partition_table\partition-table.bin",
                 "0x10000", "$boot\build\bootmenu.bin")
    # (the "launcher" slot 0x110000 now holds the Station's source-code pack, see "station")
    "doom"   = @("0x290000", "$doom\prboom-go\build\prboom-go.bin")
    "player" = @("0x410000", "$player\build\music_player.bin")
    "games"  = @("0xD30000", "$games\build\games.bin")
    # the emoji pictures (common\emoji\emoji.bin) live at the end of that slot: 0x1F0000 (up to 640 KB)
    "station" = @("0xE30000", "$station\build\station.bin", "0x110000", "$station\main\codepack.bin", "0x1F0000", "$root\common\emoji\emoji.bin")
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
        $args += $parts["boot"] + @("0xD000", "$boot\build\ota_data_initial.bin") + $parts["doom"] + $parts["player"] + $parts["games"] + $parts["station"]
        $args += @("0x710000", "$player\soundfont\TimGM6mb.sf2")
    } else {
        $args += $parts[$what]
    }
    python -m esptool --chip esp32s3 -p $port -b 921600 write_flash --flash_mode keep --flash_freq keep --flash_size keep @args
    exit $LASTEXITCODE
}
Write-Host "Unknown action $Action"
