# Paste a video link -> it gets downloaded, turned into what the ESP32 Media Player plays,
# and sent over WiFi straight onto the device's SD card (Windows; double-click "Get video from link (Windows).bat").
#   1. downloads the video with yt-dlp (free program, fetched the first time)
#   2. makes  videos\NAME.mjpeg (320x240, 24 pictures per second)  +  videos\NAME.mp3 (the sound)
#   3. sends both to the device while it shows PC Transfer (or keeps them here if the device isn't found)
# Only download videos you're allowed to (your own, or ones the site lets you save).
param(
    [string]$Link = "",       # give a link (or video file) to do just that one, without questions
    [int]$Quality = 7         # 2 = best picture / bigger files ... 10 = smaller files (smaller = sends faster)
)

$ErrorActionPreference = "Continue"
$ProgressPreference = "SilentlyContinue"
$here = $PSScriptRoot
$outDir = Join-Path $here "videos"
$toolDir = Join-Path $here "tools"
$addrFile = Join-Path $here "esp-address.txt"
New-Item -ItemType Directory -Force $outDir, $toolDir | Out-Null
$Host.UI.RawUI.WindowTitle = "Get a video from a link for the ESP32 Media Player"
$curl = Join-Path $env:SystemRoot "System32\curl.exe"
if (-not (Test-Path $curl)) { $curl = "curl.exe" }

function Say($text, $color = "Gray") { Write-Host $text -ForegroundColor $color }

# ------------------------------------------------------------------ the helper programs

function Find-Ffmpeg {
    $f = (Get-Command ffmpeg -ErrorAction SilentlyContinue).Source
    if ($f) { return $f }
    $g = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter ffmpeg.exe -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($g) { return $g.FullName }
    return $null
}

$ffmpeg = Find-Ffmpeg
if (-not $ffmpeg) {
    Say "This needs a free program called ffmpeg (it does the converting)." Yellow
    $a = Read-Host "Install it now with winget? (y/n)"
    if ($a -match '^[yYjJ]') {
        winget install --id Gyan.FFmpeg -e --accept-source-agreements --accept-package-agreements
        $ffmpeg = Find-Ffmpeg
    }
    if (-not $ffmpeg) {
        Say "ffmpeg still not found. Install it with:  winget install Gyan.FFmpeg   (then run this again)" Red
        Read-Host "Press Enter to close"; exit 1
    }
}

# yt-dlp (the downloader) lives in the tools folder, so it can keep itself up to date:
# video sites change often and an old yt-dlp stops working.
$ytdlp = Join-Path $toolDir "yt-dlp.exe"
if (-not (Test-Path $ytdlp)) {
    Say "Getting the downloader (yt-dlp, free, about 18 MB)..." Cyan
    & $curl -L -# -f -o $ytdlp "https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe"
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $ytdlp)) {
        Remove-Item $ytdlp -ErrorAction SilentlyContinue
        Say "Couldn't download yt-dlp. Check the internet and try again." Red
        Read-Host "Press Enter to close"; exit 1
    }
} else {
    $stamp = Join-Path $toolDir "last-update.txt"
    $today = (Get-Date).ToString("yyyy-MM-dd")
    if (-not (Test-Path $stamp) -or (Get-Content $stamp -ErrorAction SilentlyContinue) -ne $today) {
        Say "Checking for a newer downloader..." DarkGray
        & $ytdlp -U 2>&1 | Out-Null
        Set-Content $stamp $today -Encoding ascii
    }
}

# ------------------------------------------------------------------ the device

function Test-Esp($ip) {
    if (-not $ip) { return $false }
    $r = & $curl -s -m 4 "http://$ip/api/ls?p=/sd"
    return ($LASTEXITCODE -eq 0 -and "$r".StartsWith("["))
}

function Ask-Esp {
    Say ""
    Say "To send videos straight to the device: on the device open  PC Transfer." Yellow
    Say "It shows an address like  http://192.168.1.42  - type that number here."
    $a = Read-Host "Device address (or just press Enter to keep videos on this PC)"
    $a = ($a -replace '^\s*https?://', '' -replace '/.*$', '').Trim()
    if ($a) { Set-Content $addrFile $a -Encoding ascii }
    return $a
}

$esp = if (Test-Path $addrFile) { (Get-Content $addrFile -ErrorAction SilentlyContinue | Select-Object -First 1) } else { "" }
if ($esp) { $esp = $esp.Trim() }
if (-not $esp -and -not $Link) { $esp = Ask-Esp }

function Send-File($file, $sdPath) {
    $url = "http://$esp/api/up?p=" + [uri]::EscapeDataString($sdPath)
    # -T streams the file (no loading it all in memory); "Expect:" = start sending right away
    & $curl -f -# -X POST -H "Expect:" -H "Content-Type: application/octet-stream" -T $file $url -o NUL
    return ($LASTEXITCODE -eq 0)
}

# ------------------------------------------------------------------ names

# a name the SD card and the player's letters can show: plain letters, at most 40
function Clean-Name($title) {
    $n = $title.Normalize([Text.NormalizationForm]::FormD)
    $n = -join ($n.ToCharArray() | Where-Object { [int]$_ -ge 32 -and [int]$_ -le 126 })
    $n = $n -replace '[\\/:*?"<>|#%&{}$!@+=`~^\[\];,]', ' '
    $n = ($n -replace '\s+', ' ').Trim()
    if ($n.Length -gt 40) { $n = $n.Substring(0, 40).Trim() }
    $n = $n.TrimEnd('.', ' ')
    if (-not $n) { $n = "video" }
    $base = $n; $k = 2
    while (Test-Path (Join-Path $outDir "$n.mjpeg")) { $n = "$base ($k)"; $k++ }
    return $n
}

# ------------------------------------------------------------------ one video

function Get-One($link) {
    $tmp = Join-Path $env:TEMP ("esp-video-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
    New-Item -ItemType Directory -Force $tmp | Out-Null
    try {
        # 1. the video: a file on this PC, or a link
        $file = $null; $title = $null
        $asPath = $link.Trim('"')
        if (Test-Path -LiteralPath $asPath -PathType Leaf) {
            $file = (Get-Item -LiteralPath $asPath).FullName
            $title = [IO.Path]::GetFileNameWithoutExtension($file)
        } else {
            Say "Downloading..." Cyan
            $titleFile = Join-Path $tmp "title.txt"
            # small is plenty for a 320x240 screen (and much faster to get)
            & $ytdlp --no-playlist --newline --no-warnings --ffmpeg-location (Split-Path $ffmpeg) `
                -f "bv*[height<=480]+ba/b[height<=480]/bv*+ba/b" --merge-output-format mp4 `
                --print-to-file "%(title)s" $titleFile `
                -o (Join-Path $tmp "video.%(ext)s") -- $link
            $file = Get-ChildItem $tmp -File | Where-Object { $_.Name -like "video.*" -and $_.Extension -notmatch '\.(part|ytdl)$' } |
                Sort-Object Length -Descending | Select-Object -First 1
            if ($LASTEXITCODE -ne 0 -or -not $file) {
                Say "  The download didn't work. Is the link right? (Private videos and some sites don't work.)" Red
                return
            }
            $file = $file.FullName
            $title = if (Test-Path $titleFile) { (Get-Content $titleFile -Encoding UTF8 | Select-Object -First 1) } else { "video" }
        }

        $name = Clean-Name $title
        $picture = Join-Path $outDir "$name.mjpeg"
        $sound = Join-Path $outDir "$name.mp3"

        # 2. convert (the same as "Convert videos")
        Say "Converting  '$name'..." Cyan
        & $ffmpeg -hide_banner -loglevel error -stats -y -i $file -an `
            -vf "fps=24,scale=320:240:force_original_aspect_ratio=decrease:flags=lanczos,pad=320:240:(ow-iw)/2:(oh-ih)/2:black,format=yuvj420p" `
            -q:v $Quality -f mjpeg $picture
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path $picture)) {
            Remove-Item $picture -ErrorAction SilentlyContinue
            Say "  The picture didn't work." Red; return
        }
        & $ffmpeg -hide_banner -loglevel error -y -i $file -vn -map 0:a:0? -ac 2 -ar 44100 -b:a 128k $sound
        if (-not (Test-Path $sound) -or (Get-Item $sound).Length -lt 1000) {
            Remove-Item $sound -ErrorAction SilentlyContinue; $sound = $null
            Say "  (no sound in this video)"
        }
        $bytes = (Get-Item $picture).Length + $(if ($sound) { (Get-Item $sound).Length } else { 0 })
        Say ("  Done, {0:N1} MB." -f ($bytes / 1MB)) Green

        # 3. send it to the device
        if (-not $esp) { Say "  Saved in: $outDir  (copy it to the SD card's 'videos' folder)" Yellow; return }
        if (-not (Test-Esp $esp)) {
            Say "  The device isn't answering at $esp." Yellow
            Say "  Open PC Transfer on the device (same WiFi as this PC), then press Enter to try again."
            $a = Read-Host "  (or type a new address, or 'n' to keep it on this PC)"
            if ($a -match '^[nN]$') { Say "  Saved in: $outDir" Yellow; return }
            if ($a.Trim()) { $script:esp = ($a -replace '^\s*https?://', '' -replace '/.*$', '').Trim(); Set-Content $addrFile $script:esp -Encoding ascii }
            if (-not (Test-Esp $esp)) { Say "  Still no answer. Saved in: $outDir  (copy it to the SD card's 'videos' folder)" Yellow; return }
        }
        $mins = [math]::Ceiling($bytes / 110KB / 60)
        Say "Sending to the device (about $mins min - keep PC Transfer open)..." Cyan
        $ok = $true
        if ($sound) { $ok = Send-File $sound "/sd/videos/$name.mp3" }
        if ($ok) { $ok = Send-File $picture "/sd/videos/$name.mjpeg" }
        if ($ok) {
            Say "  On the device! Open Media Player > Videos > '$name'." Green
        } else {
            Say "  Sending stopped halfway. The video is still saved in: $outDir" Red
            Say "  (try again with the same link, or copy it to the SD card's 'videos' folder)"
        }
    } finally {
        Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# ------------------------------------------------------------------ main loop

if ($Link) { Get-One $Link; exit 0 }

Say ""
Say " Get a video from a link  ->  ESP32 Media Player" Cyan
Say " Works with YouTube, TikTok and many other sites. Only get videos you're allowed to." DarkGray
if ($esp) { Say " Sending to the device at $esp  (type 'address' to change it)" DarkGray }
while ($true) {
    Say ""
    $link = Read-Host "Paste a link (or drag a video file here, or press Enter to stop)"
    $link = $link.Trim()
    if (-not $link) { break }
    if ($link -eq "address") { $esp = Ask-Esp; continue }
    Get-One $link
}
