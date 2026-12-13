# Paste video links -> they get downloaded into VIDEO-IN, then "Convert videos" turns them into
# videos\NAME.mp4 for the ESP32 Media Player (Windows; double-click "Get video from link (Windows).bat").
# At the end it can also send the new videos to the device over WiFi (PC Transfer).
# Only download videos you're allowed to (your own, or ones the site lets you save).
param(
    [string]$Links = ""   # links separated by spaces: do them without the questions (for testing)
)

$ErrorActionPreference = "Continue"
$ProgressPreference = "SilentlyContinue"
$here = $PSScriptRoot
$inDir = Join-Path $here "VIDEO-IN"
$outDir = Join-Path $here "videos"
$toolDir = Join-Path $here "tools"
$addrFile = Join-Path $here "esp-address.txt"
New-Item -ItemType Directory -Force $inDir, $outDir, $toolDir | Out-Null
$Host.UI.RawUI.WindowTitle = "Get videos from links for the ESP32 Media Player"
$curl = Join-Path $env:SystemRoot "System32\curl.exe"
if (-not (Test-Path $curl)) { $curl = "curl.exe" }
$quiet = [bool]$Links

function Say($text, $color = "Gray") { Write-Host $text -ForegroundColor $color }
function Pause-End { if (-not $quiet) { Read-Host "Press Enter to close" | Out-Null } }

# ------------------------------------------------------------------ the helper programs

function Find-Ffmpeg {
    $f = (Get-Command ffmpeg -ErrorAction SilentlyContinue).Source
    if ($f) { return $f }
    $g = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter ffmpeg.exe -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($g) { return $g.FullName }
    return $null
}

# yt-dlp (the downloader) lives in the tools folder, so it can keep itself up to date:
# video sites change often and an old yt-dlp stops working.
$ytdlp = Join-Path $toolDir "yt-dlp.exe"
if (-not (Test-Path $ytdlp)) {
    Say "Getting the downloader (yt-dlp, free, about 20 MB)..." Cyan
    & $curl -L -# -f -o $ytdlp "https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe"
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $ytdlp)) {
        Remove-Item $ytdlp -ErrorAction SilentlyContinue
        Say "Couldn't download yt-dlp. Check the internet and try again." Red
        Pause-End; exit 1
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

# ------------------------------------------------------------------ names

# a name the SD card and the player's letters can show: plain letters, at most 40
function Clean-Name($title) {
    $n = "$title".Normalize([Text.NormalizationForm]::FormD)
    $n = -join ($n.ToCharArray() | Where-Object { [int]$_ -ge 32 -and [int]$_ -le 126 })
    $n = $n -replace '[\\/:*?"<>|#%&{}$!@+=`~^\[\];,]', ' '
    $n = ($n -replace '\s+', ' ').Trim()
    if ($n.Length -gt 40) { $n = $n.Substring(0, 40).Trim() }
    $n = $n.TrimEnd('.', ' ')
    if (-not $n) { $n = "video" }
    $base = $n; $k = 2
    while ((Test-Path (Join-Path $outDir "$n.mjpeg")) -or (Test-Path (Join-Path $outDir "$n.mp4")) -or (Get-ChildItem $inDir -File -Filter "$n.*" -ErrorAction SilentlyContinue)) {
        $n = "$base ($k)"; $k++
    }
    return $n
}

# ------------------------------------------------------------------ 1. the links

if ($quiet) {
    $line = $Links
} else {
    Say ""
    Say " +----------------------------------------------------------------------------+" Cyan
    Say " |  GET VIDEOS FROM LINKS  (YouTube, TikTok, ...)  ->  ESP32 Media Player     |" Cyan
    Say " |  Paste links with a space between them. Press Enter when you're done.      |" Cyan
    Say " +----------------------------------------------------------------------------+" Cyan
    Say "  Only get videos you're allowed to (your own, or ones the site lets you save)." DarkGray
    Say ""
    $line = Read-Host " Links"
}
$list = @($line -split '[\s,]+' | Where-Object { $_ })
$urls = @($list | Where-Object { $_ -match '^https?://' })
foreach ($x in ($list | Where-Object { $_ -notmatch '^https?://' })) { Say "  (skipped '$x': not a link)" Yellow }
if (-not $urls) {
    Say " No links. Nothing to do." Yellow
    Pause-End; exit 0
}

# ------------------------------------------------------------------ 2. download them into VIDEO-IN

$ffmpeg = Find-Ffmpeg
$ffmpegArgs = if ($ffmpeg) { @("--ffmpeg-location", (Split-Path $ffmpeg)) } else { @() }

# one link -> VIDEO-IN.  Gives back "ok", "bot" (YouTube thinks this PC is a robot) or "fail"
function Get-One($url1) {
    $tmp = Join-Path $env:TEMP ("esp-video-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
    New-Item -ItemType Directory -Force $tmp | Out-Null
    try {
        $titleFile = Join-Path $tmp "title.txt"
        $script:bot = $false
        # small is plenty for the 320x240 screen (and much faster to get)
        & $ytdlp --no-playlist --newline --no-warnings --sleep-requests 1 @ffmpegArgs `
            -f "bv*[height<=480]+ba/b[height<=480]/bv*+ba/b" --merge-output-format mp4 `
            --print-to-file "%(title)s" $titleFile `
            -o (Join-Path $tmp "video.%(ext)s") -- $url1 2>&1 | ForEach-Object {
                $l = "$_"
                if ($l -match 'not a bot|confirm your age|HTTP Error 429') { $script:bot = $true }
                elseif ($l -match '^\[download\]|^\[Merger\]|^ERROR') { Write-Host "  $l" -ForegroundColor DarkGray }
            }
        $code = $LASTEXITCODE
        if ($script:bot) { return "bot" }
        $file = Get-ChildItem $tmp -File | Where-Object { $_.Name -like "video.*" -and $_.Extension -notmatch '\.(part|ytdl)$' } |
            Sort-Object Length -Descending | Select-Object -First 1
        if ($code -ne 0 -or -not $file) { return "fail" }
        $title = if (Test-Path $titleFile) { Get-Content $titleFile -Encoding UTF8 | Select-Object -First 1 } else { "video" }
        $name = Clean-Name $title
        Move-Item -LiteralPath $file.FullName -Destination (Join-Path $inDir "$name$($file.Extension)")
        Say "  Saved as  VIDEO-IN\$name$($file.Extension)" Green
        return "ok"
    } finally {
        Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# Cloudflare WARP (a VPN): YouTube often blocks its addresses as "robots"
$warp = (Get-Command warp-cli -ErrorAction SilentlyContinue).Source
function Warp-On { if (-not $warp) { return $false }; return ((& $warp status 2>$null) -join " ") -match 'Status update:\s*Connected' }
$warpTurnedOff = $false

$got = 0; $failed = @(); $todo = @($urls); $tries = 0
try {
    while ($todo.Count -gt 0) {
        $blocked = @()
        for ($i = 0; $i -lt $todo.Count; $i++) {
            Say ""
            Say "[$($got + $failed.Count + 1)/$($urls.Count)] Downloading  $($todo[$i])" Cyan
            $r = Get-One $todo[$i]
            if ($r -eq "ok") { $got++ }
            elseif ($r -eq "fail") { Say "  That one didn't work. Is the link right? (Private videos and some sites don't work.)" Red; $failed += $todo[$i] }
            else { $blocked = @($todo[$i..($todo.Count - 1)]); break }   # blocked: the rest would be too
        }
        $todo = @()
        if (-not $blocked) { break }

        Say ""
        Say "YouTube says: 'Sign in to confirm you're not a bot'. It thinks this PC is a robot." Yellow
        $tries++
        if ($tries -gt 2) {
            Say "Still blocked, so I stopped. Try again later (or tomorrow): YouTube lets you back in after a while." Red
            $failed += $blocked; break
        }
        if (-not $warpTurnedOff -and (Warp-On)) {
            Say "That happens a lot through Cloudflare WARP (the VPN that's on)." Yellow
            $a = if ($quiet) { "n" } else { Read-Host "Turn WARP off while downloading? It turns back on at the end. (y/n)" }
            if ($a -match '^[yYjJ]') {
                & $warp disconnect | Out-Null
                $warpTurnedOff = $true
                Start-Sleep 4
                $todo = $blocked; continue
            }
        }
        Say "Waiting 1 minute, then trying the other $($blocked.Count) again..." Yellow
        Start-Sleep 60
        $todo = $blocked
    }
} finally {
    if ($warpTurnedOff) { & $warp connect | Out-Null; Say "(WARP is back on)" DarkGray }
}
Say ""
Say "Downloaded $got of $($urls.Count)." $(if ($failed) { "Yellow" } else { "Green" })
foreach ($f in $failed) { Say "  didn't work: $f" Yellow }
if ($got -eq 0) { Pause-End; exit 1 }

# ------------------------------------------------------------------ 3. convert (VIDEO-IN -> videos)

$start = Get-Date
& (Join-Path $here "convert-videos.ps1") -NoPause
$new = @(Get-ChildItem $outDir -File | Where-Object { $_.Extension -match '^\.(mp4|mjpeg)$' -and $_.LastWriteTime -ge $start })
if (-not $new) { Pause-End; exit 0 }

# ------------------------------------------------------------------ 4. send to the device (if you want)

function Test-Esp($ip) {
    if (-not $ip) { return $false }
    $r = & $curl -s -m 4 "http://$ip/api/ls?p=/sd"
    return ($LASTEXITCODE -eq 0 -and "$r".StartsWith("["))
}

$esp = if (Test-Path $addrFile) { "$(Get-Content $addrFile -ErrorAction SilentlyContinue | Select-Object -First 1)".Trim() } else { "" }
if ($esp -notmatch '^\d{1,3}(\.\d{1,3}){3}(:\d+)?$') { $esp = "" }   # a saved address that isn't one (like a pasted link)
$mb = ($new | ForEach-Object { $_.Length + $(if (Test-Path ([IO.Path]::ChangeExtension($_.FullName, ".mp3"))) { (Get-Item ([IO.Path]::ChangeExtension($_.FullName, ".mp3"))).Length } else { 0 }) } | Measure-Object -Sum).Sum
$mins = [math]::Ceiling($mb / 110KB / 60)
Say ""
while (-not (Test-Esp $esp)) {
    if ($esp) { Say "The device isn't answering at $esp." Yellow }
    if ($quiet) { exit 0 }
    Say "Send the new videos to the device over WiFi too? (about $mins min)" Cyan
    Say "  Open PC Transfer on the device and type the address it shows (like 192.168.1.42),"
    $a = Read-Host "  or just press Enter to skip"
    $a = ($a -replace '^\s*https?://', '' -replace '/.*$', '').Trim()
    if (-not $a) { Say "OK, copy the 'videos' folder onto the SD card yourself." Yellow; Pause-End; exit 0 }
    if ($a -notmatch '^\d{1,3}(\.\d{1,3}){3}(:\d+)?$') {
        Say "  '$a' isn't a device address. It looks like 192.168.1.42 (numbers and dots, shown in PC Transfer)." Red
        $esp = ""; continue
    }
    $esp = $a
    Set-Content $addrFile $esp -Encoding ascii
}

Say "Sending $($new.Count) video(s) to the device at $esp (about $mins min - keep PC Transfer open)..." Cyan
$sentOk = 0
foreach ($v in $new) {
    Say "  $($v.BaseName)"
    $ok = $true
    $snd = [IO.Path]::ChangeExtension($v.FullName, ".mp3")
    foreach ($f in @($snd, $v.FullName)) {
        if (-not $ok -or -not (Test-Path $f)) { continue }
        $url = "http://$esp/api/up?p=" + [uri]::EscapeDataString("/sd/videos/" + (Split-Path $f -Leaf))
        # -T streams the file; "Expect:" = start sending right away
        & $curl -f -# -X POST -H "Expect:" -H "Content-Type: application/octet-stream" -T $f $url -o NUL
        $ok = ($LASTEXITCODE -eq 0)
    }
    if ($ok) { $sentOk++ } else { Say "    sending stopped halfway (it's still in the 'videos' folder)" Red }
}
Say ""
Say "Sent $sentOk of $($new.Count). On the device: Media Player > Videos." $(if ($sentOk -eq $new.Count) { "Green" } else { "Yellow" })
Pause-End
