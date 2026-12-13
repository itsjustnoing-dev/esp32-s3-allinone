# Puts the time-lapse app back on the camera board (ESP32-S3-CAM), exactly as it was on 2026-12-13.
# Use:  powershell -ExecutionPolicy Bypass -File C:\Users\whois\esp\timelaps\restore.ps1 COM22
param([string]$Port = "COM22")
$py = "$env:USERPROFILE\.espressif\python_env\idf5.3_py3.12_env\Scripts\python.exe"
$img = Join-Path $PSScriptRoot "camera-full-16MB.bin"
$sum = "F9EFC0DF0B4482A9C16360128DB3F1831053800DA5AC3F9D769C29E11478F5F3"
if ((Get-FileHash $img -Algorithm SHA256).Hash -ne $sum) { Write-Host "The backup file is damaged - nothing was changed."; exit 1 }
& $py -m esptool --chip esp32s3 -p $Port -b 921600 write_flash --flash_size keep 0x0 $img
