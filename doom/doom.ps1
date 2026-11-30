# Helper for building/flashing DOOM.
# Usage:  .\doom.ps1 build            (compile)
#         .\doom.ps1 flash COM5       (first-time full install to the board)
#         .\doom.ps1 monitor COM5     (watch the board's log messages, Ctrl+] to quit)
param([string]$Action = "build", [string]$Port = "")

$venv = "$env:USERPROFILE\.espressif\python_env\idf5.3_py3.12_env\Scripts"
$env:IDF_PYTHON_ENV_PATH = Split-Path $venv
$env:PATH = "$venv;$env:PATH"
. "$env:USERPROFILE\esp\esp-idf\export.ps1" | Out-Null

Set-Location "$PSScriptRoot\retro-go"
$common = @("--target", "esp32-s3-doom")
if ($Port) { $common += @("--port", $Port) }

switch ($Action) {
    "build"   { python rg_tool.py @common build-img launcher prboom-go }
    "flash"   { python rg_tool.py @common install launcher prboom-go }
    "monitor" { python rg_tool.py @common monitor launcher }
    default   { Write-Host "Unknown action: $Action" }
}
exit $LASTEXITCODE
