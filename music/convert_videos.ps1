# Converts MP4 (and MKV/MOV/AVI/WEBM) videos into the format the ESP32 Media Player plays:
#   NAME.mjpeg  - 320x240 picture, 24 frames per second
#   NAME.mp3    - soundtrack
#
# How to use:
#   1. Put your videos in the "videos_in" folder next to this script (it's created the first time).
#   2. Right-click this file -> "Run with PowerShell"   (or run:  .\convert_videos.ps1)
#   3. Copy everything from "videos_out" into a folder called "videos" on the SD card.
param(
    [string]$InDir = "$PSScriptRoot\videos_in",
    [string]$OutDir = "$PSScriptRoot\videos_out",
    [int]$Quality = 6      # 2 = best picture / bigger files ... 10 = smaller files
)

$ffmpeg = (Get-Command ffmpeg -ErrorAction SilentlyContinue).Source
if (-not $ffmpeg) {
    $guess = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter ffmpeg.exe -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($guess) { $ffmpeg = $guess.FullName }
}
if (-not $ffmpeg) {
    Write-Host "ffmpeg not found. Install it with:  winget install Gyan.FFmpeg" -ForegroundColor Red
    Read-Host "Press Enter to close"; exit 1
}

New-Item -ItemType Directory -Force $InDir, $OutDir | Out-Null
$videos = Get-ChildItem $InDir -File | Where-Object { $_.Extension -match '^\.(mp4|m4v|mkv|mov|avi|webm)$' }
if (-not $videos) {
    Write-Host "No videos found. Put your MP4 files in:" -ForegroundColor Yellow
    Write-Host "  $InDir"
    Read-Host "Press Enter to close"; exit 0
}

$i = 0
foreach ($v in $videos) {
    $i++
    $name = $v.BaseName
    Write-Host "[$i/$($videos.Count)] $name" -ForegroundColor Cyan
    $picture = Join-Path $OutDir "$name.mjpeg"
    $sound = Join-Path $OutDir "$name.mp3"

    # Picture: fit inside 320x240 keeping the shape, black bars where needed
    & $ffmpeg -hide_banner -loglevel error -stats -y -i $v.FullName -an `
        -vf "fps=24,scale=320:240:force_original_aspect_ratio=decrease:flags=lanczos,pad=320:240:(ow-iw)/2:(oh-ih)/2:black,format=yuvj420p" `
        -q:v $Quality -f mjpeg $picture
    if ($LASTEXITCODE -ne 0) { Write-Host "  picture failed" -ForegroundColor Red; continue }

    # Sound: stereo MP3, 44.1 kHz, 128 kbps (skipped if the video has no sound)
    & $ffmpeg -hide_banner -loglevel error -y -i $v.FullName -vn -map 0:a:0? -ac 2 -ar 44100 -b:a 128k $sound
    if (-not (Test-Path $sound) -or (Get-Item $sound).Length -lt 1000) { Remove-Item $sound -ErrorAction SilentlyContinue; Write-Host "  (no sound)" }

    $mb = [math]::Round(((Get-Item $picture).Length + $(if (Test-Path $sound) { (Get-Item $sound).Length } else { 0 })) / 1MB, 1)
    Write-Host "  done, $mb MB" -ForegroundColor Green
}

Write-Host ""
Write-Host "Finished! Copy everything in this folder to \videos on the SD card:" -ForegroundColor Green
Write-Host "  $OutDir"
Read-Host "Press Enter to close"
