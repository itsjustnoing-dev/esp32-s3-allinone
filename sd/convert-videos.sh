#!/usr/bin/env bash
# Turns your videos into what the ESP32 Media Player plays (Mac and Linux).
#   The ESP32-P4 board:   VIDEO-IN/anything.mkv  ->  videos/anything.mp4    (H.264 picture + AAC sound, one small file)
#   The old S3 board:     ... old                ->  videos/anything.mjpeg + videos/anything.mp3
# Run it:   bash convert-videos.sh        (old board: bash convert-videos.sh old)
#               (on a Mac you can also double-click "Convert videos (Mac).command")
# Works in this folder on the computer AND copied onto the SD card itself (then the results go straight to /videos).
# Videos that were already converted (and didn't change) are skipped.
QUALITY=6   # 2 = best picture / bigger files ... 10 = smaller files

cd "$(dirname "$0")" || exit 1
mkdir -p VIDEO-IN videos
ext=mp4; [ "$1" = "old" ] && ext=mjpeg

if ! command -v ffmpeg >/dev/null 2>&1; then
    echo "This needs a free program called ffmpeg (it does the converting)."
    if command -v brew >/dev/null 2>&1; then
        read -r -p "Install it now with Homebrew? (y/n) " a
        [[ "$a" =~ ^[yYjJ] ]] && brew install ffmpeg
    elif command -v apt-get >/dev/null 2>&1; then
        read -r -p "Install it now with apt (asks for your password)? (y/n) " a
        [[ "$a" =~ ^[yYjJ] ]] && sudo apt-get install -y ffmpeg
    elif command -v dnf >/dev/null 2>&1; then
        read -r -p "Install it now with dnf (asks for your password)? (y/n) " a
        [[ "$a" =~ ^[yYjJ] ]] && sudo dnf install -y ffmpeg
    fi
    if ! command -v ffmpeg >/dev/null 2>&1; then
        echo "ffmpeg still not found. Mac: brew install ffmpeg    Linux: sudo apt install ffmpeg"
        read -r -p "Press Enter to close" _; exit 1
    fi
fi

shopt -s nullglob nocaseglob
files=(VIDEO-IN/*.{mp4,m4v,mkv,mov,avi,webm,3gp,wmv,flv,gif,mpg,mpeg,ts})
if [ ${#files[@]} -eq 0 ]; then
    echo
    echo "No videos found. Drop your videos in:  $(pwd)/VIDEO-IN"
    read -r -p "Press Enter to close" _; exit 0
fi

echo
echo " Converting ${#files[@]} video(s)"
echo "  from: $(pwd)/VIDEO-IN"
echo "  to:   $(pwd)/videos"
echo
i=0; made=0; skipped=0
for v in "${files[@]}"; do
    i=$((i + 1))
    base="$(basename "$v")"
    name="${base%.*}"
    picture="videos/$name.$ext"
    sound="videos/$name.mp3"
    if [ -f "$picture" ] && [ "$picture" -nt "$v" ]; then
        echo "[$i/${#files[@]}] $name  (already done)"
        skipped=$((skipped + 1))
        continue
    fi
    echo "[$i/${#files[@]}] $name"
    if [ "$ext" = "mp4" ]; then
        # H.264 "baseline" = the kind the ESP32-P4 can play, as big as fits the 320x240 screen, at most 30 per second
        if ffmpeg -nostdin -hide_banner -loglevel error -stats -y -i "$v" -map 0:v:0 -map "0:a:0?" -fpsmax 30 \
            -vf "scale=320:240:force_original_aspect_ratio=decrease:force_divisible_by=2:flags=lanczos" \
            -c:v libx264 -profile:v baseline -pix_fmt yuv420p -preset slow -crf $((QUALITY + 14)) -maxrate 2500k -bufsize 2500k \
            -force_key_frames "expr:gte(t,n_forced*2)" -c:a aac -b:a 160k -ar 44100 -ac 2 -movflags +faststart -f mp4 "videos/$name.part"; then
            mv -f "videos/$name.part" "$picture"; echo "  done"; made=$((made + 1))
        else
            rm -f "videos/$name.part"; echo "  that didn't work"
        fi
        continue
    fi
    # picture: fit inside 320x240 keeping the shape, black bars where needed
    if ! ffmpeg -hide_banner -loglevel error -stats -y -i "$v" -an \
        -vf "fps=24,scale=320:240:force_original_aspect_ratio=decrease:flags=lanczos,pad=320:240:(ow-iw)/2:(oh-ih)/2:black,format=yuvj420p" \
        -q:v "$QUALITY" -f mjpeg "$picture"; then
        echo "  the picture didn't work"
        continue
    fi
    # sound: stereo MP3, 44.1 kHz, 128 kbps (no file when the video has no sound)
    ffmpeg -hide_banner -loglevel error -y -i "$v" -vn -map "0:a:0?" -ac 2 -ar 44100 -b:a 128k "$sound"
    if [ ! -f "$sound" ] || [ "$(wc -c < "$sound")" -lt 1000 ]; then rm -f "$sound"; echo "  (no sound in this video)"; fi
    echo "  done"
    made=$((made + 1))
done

echo
echo "Finished! $made new, $skipped were already done."
if [ -d roms ] || [ -d songs ]; then
    echo "They're already on the SD card - put it back in the device and open Media > Videos."
else
    echo "Now copy the 'videos' folder onto the SD card (into its main folder)."
fi
read -r -p "Press Enter to close" _
