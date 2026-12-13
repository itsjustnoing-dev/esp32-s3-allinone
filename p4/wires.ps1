# Live wire check: puts the wire test on the P4 (in the empty DOOM slot), starts it, and shows the result here.
param([string]$Port = "COM25", [int]$Seconds = 0)
$env:IDF_PYTHON_ENV_PATH = "$env:USERPROFILE\.espressif\python_env\idf5.5_py3.12_env"
$py = "$env:IDF_PYTHON_ENV_PATH\Scripts\python.exe"
$env:IDF_PATH = "$PSScriptRoot\..\esp-idf-p4"
Write-Host "Starting the wire test on the P4 ($Port)..."
$bin = "$PSScriptRoot\wiretest\build\wiretest.bin"
if (Test-Path $bin) { & $py -m esptool --chip esp32p4 -p $Port -b 921600 write_flash --flash_mode keep --flash_freq keep --flash_size keep 0xDC0000 $bin | Out-Null }
& $py "$env:IDF_PATH\components\app_update\otatool.py" -p $Port -b 921600 --esptool-args chip=esp32p4 --partition-table-offset 0x8000 switch_ota_partition --name prboom-go *> $null
if ($Seconds) { & $py "$PSScriptRoot\wires.py" $Port $Seconds } else { & $py "$PSScriptRoot\wires.py" $Port }
