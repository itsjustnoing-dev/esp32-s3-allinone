# Helper for the music player.
# Usage:  .\music.ps1 build          (compile)
#         .\music.ps1 flash COM9     (compile + install on the board)
#         .\music.ps1 monitor COM9   (watch log messages, Ctrl+] to quit)
#         .\music.ps1 soundfont COM9 (write the General MIDI SoundFont, only needed once)
param([string]$Action = "build", [string]$Port = "")

$venv = "$env:USERPROFILE\.espressif\python_env\idf5.3_py3.12_env\Scripts"
$env:IDF_PYTHON_ENV_PATH = Split-Path $venv
$env:PATH = "$venv;$env:PATH"
. "$env:USERPROFILE\esp\esp-idf\export.ps1" | Out-Null

Set-Location $PSScriptRoot
$p = @()
if ($Port) { $p = @("-p", $Port) }
switch ($Action) {
    "build"   { idf.py set-target esp32s3 2>$null | Out-Null; idf.py build }
    # All-in-one layout: the player lives at 0x410000 (see ..llinone\partitions.csv)
    "flash"   { python -m esptool --chip esp32s3 @p -b 921600 write_flash 0x410000 build\music_player.bin }
    "monitor" { idf.py @p monitor }
    "soundfont" { python -m esptool @p -b 921600 write_flash 0x710000 soundfont\TimGM6mb.sf2 }
    default   { Write-Host "Unknown action: $Action" }
}
exit $LASTEXITCODE
