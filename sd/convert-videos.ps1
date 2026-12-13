# Turns your videos into what the ESP32 Media Player plays (Windows; double-click "Convert videos (Windows).bat").
#   The ESP32-P4 board:   VIDEO-IN\anything.mkv  ->  videos\anything.mp4    (H.264 picture + AAC sound, one small file)
#   The old S3 board:     ... -Old                ->  videos\anything.mjpeg  (320x240 picture, 24 per second)
#   ("Convert videos - OLD board (Windows).bat")      videos\anything.mp3    (the sound)
# Works in this folder on the PC AND copied onto the SD card itself (then the results go straight to \videos).
# Videos that were already converted (and didn't change) are skipped.
param(
    [int]$Quality = 6,   # 2 = best picture / bigger files ... 10 = smaller files
    [switch]$Old,        # for the old ESP32-S3 board: .mjpeg + .mp3
    [switch]$NoPause     # don't wait for Enter at the end (when "Get video from link" runs it)
)
function Pause-End { if (-not $NoPause) { Read-Host "Press Enter to close" | Out-Null } }

$here = $PSScriptRoot
$inDir = Join-Path $here "VIDEO-IN"
$outDir = Join-Path $here "videos"
New-Item -ItemType Directory -Force $inDir, $outDir | Out-Null
$Host.UI.RawUI.WindowTitle = "Convert videos for the ESP32 Media Player"

function Find-Ffmpeg {
    $f = (Get-Command ffmpeg -ErrorAction SilentlyContinue).Source
    if ($f) { return $f }
    $g = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter ffmpeg.exe -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($g) { return $g.FullName }
    return $null
}

$ffmpeg = Find-Ffmpeg
if (-not $ffmpeg) {
    Write-Host "This needs a free program called ffmpeg (it does the converting)." -ForegroundColor Yellow
    $a = Read-Host "Install it now with winget? (y/n)"
    if ($a -match '^[yYjJ]') {
        winget install --id Gyan.FFmpeg -e --accept-source-agreements --accept-package-agreements
        $ffmpeg = Find-Ffmpeg
    }
    if (-not $ffmpeg) {
        Write-Host "ffmpeg still not found. Install it with:  winget install Gyan.FFmpeg   (then run this again)" -ForegroundColor Red
        Pause-End; exit 1
    }
}

$videos = Get-ChildItem $inDir -File | Where-Object { $_.Extension -match '^\.(mp4|m4v|mkv|mov|avi|webm|3gp|wmv|flv|gif|mpg|mpeg|ts)$' }
if (-not $videos) {
    Write-Host ""
    Write-Host "No videos found. Drop your videos in:" -ForegroundColor Yellow
    Write-Host "  $inDir"
    Pause-End; exit 0
}

Write-Host ""
Write-Host " Converting $($videos.Count) video(s)" -ForegroundColor Cyan
Write-Host "  from: $inDir"
Write-Host "  to:   $outDir"
Write-Host ""
$i = 0; $made = 0; $skipped = 0
foreach ($v in $videos) {
    $i++
    $name = $v.BaseName
    $picture = Join-Path $outDir "$name.$(if ($Old) { 'mjpeg' } else { 'mp4' })"
    $sound = Join-Path $outDir "$name.mp3"
    if ((Test-Path $picture) -and (Get-Item $picture).LastWriteTime -gt $v.LastWriteTime) {
        Write-Host "[$i/$($videos.Count)] $name  (already done)" -ForegroundColor DarkGray
        $skipped++
        continue
    }
    Write-Host "[$i/$($videos.Count)] $name" -ForegroundColor Cyan

    if (-not $Old) {
        # H.264 "baseline" = the kind the ESP32-P4 can play. As big as fits the 320x240 screen, at most 30 per second,
        # a complete picture every 2 seconds (so jumping in the video is quick).
        $tmp = Join-Path $outDir "$name.part"
        & $ffmpeg -hide_banner -loglevel error -stats -y -i $v.FullName -map 0:v:0 -map 0:a:0? -fpsmax 30 `
            -vf "scale=320:240:force_original_aspect_ratio=decrease:force_divisible_by=2:flags=lanczos" `
            -c:v libx264 -profile:v baseline -pix_fmt yuv420p -preset slow -crf ($Quality + 14) -maxrate 2500k -bufsize 2500k `
            -force_key_frames "expr:gte(t,n_forced*2)" -c:a aac -b:a 160k -ar 44100 -ac 2 -movflags +faststart -f mp4 $tmp
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $tmp)) {
            Remove-Item -LiteralPath $tmp -ErrorAction SilentlyContinue   # (a half finished file)
            Write-Host "  that didn't work" -ForegroundColor Red; continue
        }
        Move-Item -LiteralPath $tmp -Destination $picture -Force
        Write-Host "  done, $([math]::Round((Get-Item -LiteralPath $picture).Length / 1MB, 1)) MB" -ForegroundColor Green
        $made++
        continue
    }

    # picture: fit inside 320x240 keeping the shape, black bars where needed
    & $ffmpeg -hide_banner -loglevel error -stats -y -i $v.FullName -an `
        -vf "fps=24,scale=320:240:force_original_aspect_ratio=decrease:flags=lanczos,pad=320:240:(ow-iw)/2:(oh-ih)/2:black,format=yuvj420p" `
        -q:v $Quality -f mjpeg $picture
    if ($LASTEXITCODE -ne 0) { Write-Host "  the picture didn't work" -ForegroundColor Red; continue }

    # sound: stereo MP3, 44.1 kHz, 128 kbps (no file when the video has no sound)
    & $ffmpeg -hide_banner -loglevel error -y -i $v.FullName -vn -map 0:a:0? -ac 2 -ar 44100 -b:a 128k $sound
    if (-not (Test-Path $sound) -or (Get-Item $sound).Length -lt 1000) { Remove-Item $sound -ErrorAction SilentlyContinue; Write-Host "  (no sound in this video)" }

    $mb = [math]::Round(((Get-Item $picture).Length + $(if (Test-Path $sound) { (Get-Item $sound).Length } else { 0 })) / 1MB, 1)
    Write-Host "  done, $mb MB" -ForegroundColor Green
    $made++
}

Write-Host ""
Write-Host "Finished! $made new, $skipped were already done." -ForegroundColor Green
if (-not (Test-Path (Join-Path $here "roms")) -and -not (Test-Path (Join-Path $here "songs"))) {
    Write-Host "Now copy the 'videos' folder onto the SD card (into its main folder)." -ForegroundColor Yellow
} else {
    Write-Host "They're already on the SD card - put it back in the device and open Media > Videos." -ForegroundColor Yellow
}
Pause-End
