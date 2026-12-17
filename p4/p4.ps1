# The ESP32-P4-NANO (new main board).
#   .\p4.ps1 build            build everything        .\p4.ps1 build boot|games|player|station|doom
#   .\p4.ps1 flash COM25      flash everything        .\p4.ps1 flash COM25 boot|games|player|station|doom|soundfont
#   .\p4.ps1 restore COM25    put Waveshare's original demo back (from backup\)
param([string]$Action = "build", [string]$Arg1 = "", [string]$Arg2 = "")
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$venv = "$env:USERPROFILE\.espressif\python_env\idf5.5_py3.12_env\Scripts"
$env:IDF_PYTHON_ENV_PATH = Split-Path $venv
$env:PATH = "$venv;" + (($env:PATH -split ';' | Where-Object { $_ -notmatch 'CMake.bin' }) -join ';')
$env:IDF_PATH = "$root\..\esp-idf-p4"
. "$root\..\esp-idf-p4\export.ps1" | Out-Null
$ErrorActionPreference = "Continue"
$bins = @{ boot = "bootmenu"; games = "games"; player = "music_player"; station = "station"; doom = "doom"; wiretest = "wiretest" }
$addr = @{ boot = "0x10000"; games = "0x9C0000"; player = "0x320000"; station = "0xBC0000"; doom = "0xDC0000"; wiretest = "0xDC0000" }
$order = @("boot", "player", "games", "station", "doom")
if ("wiretest" -in $Arg1, $Arg2) { $order = @("wiretest") }   # a test program for the wires, in the DOOM slot (flash doom again afterwards)

if ($Action -eq "build") {
    foreach ($p in $order) {
        if ($Arg1 -ne "" -and $Arg1 -ne $p) { continue }
        if ($p -eq "station") { python "$root\..\allinone\station\make_codepack.py" }
        idf.py -C "$root\$p" build
        if ($LASTEXITCODE) { exit 1 }
    }
    exit 0
}
$port = $Arg1
if ($Action -eq "restore") {
    python -m esptool --chip esp32p4 -p $port -b 921600 write_flash 0x0 "$root\backup\waveshare_demo_full_16MB.bin"
    exit $LASTEXITCODE
}
if ($Action -eq "flash") {
    $files = @()
    if ($Arg2 -eq "" -or $Arg2 -eq "boot") {
        $files += "0x2000", "$root\boot\build\bootloader\bootloader.bin", "0x8000", "$root\boot\build\partition_table\partition-table.bin"
        $files += "0xD000", "$root\boot\build\ota_data_initial.bin"
        $files += "0x1A0000", "$root\..\allinone\station\main\codepack.bin", "0x280000", "$root\..\allinone\common\emoji\emoji.bin"
    }
    foreach ($p in $order) {
        $bin = "$root\$p\build\$($bins[$p]).bin"
        if (($Arg2 -eq "" -or $Arg2 -eq $p) -and (Test-Path $bin)) { $files += $addr[$p], $bin }
    }
    if ($Arg2 -eq "" -or $Arg2 -eq "soundfont") { $files += "0x520000", "$root\..\music\soundfont\TimGM6mb_small.sf2" }
    python -m esptool --chip esp32p4 -p $port -b 921600 write_flash --flash_mode keep --flash_freq keep --flash_size keep @files
    exit $LASTEXITCODE
}
Write-Host "Unknown action $Action"
