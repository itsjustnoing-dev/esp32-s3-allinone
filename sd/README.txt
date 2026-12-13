VIDEOS FOR THE ESP32 MEDIA PLAYER
=================================

1. Drop any videos (MP4, MOV, MKV, AVI, WEBM...) into the VIDEO-IN folder.

2. Run the converter:
     Windows : double-click  "Convert videos (Windows).bat"
     Mac     : double-click  "Convert videos (Mac).command"   (first time: right-click > Open)
     Linux   : bash convert-videos.sh
   (Still using the old ESP32-S3 board? "Convert videos - OLD board (Windows).bat",
    or: bash convert-videos.sh old. That makes NAME.mjpeg + NAME.mp3 instead.)

   The first time it may ask to install ffmpeg (free, it does the converting). Say yes.

3. The results go into the "videos" folder:  NAME.mp4 (picture + sound in one file).
   Copy the "videos" folder onto the SD card, into its main folder.

   Tip: you can also copy this whole folder (VIDEO-IN + the converter files) onto the SD card
   and run the converter there: the videos then go straight into the SD card's videos folder.

   Why convert? The little chip can play H.264 "baseline" up to 1280x720, not the "High" kind that phones
   and YouTube use. An MP4 that can't play says so on the screen: just run it through the converter.

In the Media Player: Videos. While a video plays:
     left / right       = jump back / forward
     click              = pause
     up / down          = volume
     SELECT             = speed (0.2x ... 2x)
     START              = next video
     tap or drag the time bar = go to that spot


GET VIDEOS FROM LINKS (YouTube, TikTok, ...) - Windows
======================================================

1. Double-click  "Get video from link (Windows).bat".
   (The first time it downloads a free helper called yt-dlp.)
2. Paste your links in the bar, with a space between them. Press Enter when you're done.
3. It downloads them all into VIDEO-IN (as .mp4), then runs the converter:
   the .mp4 files land in the "videos" folder.
4. At the end it asks if it should send the new videos to the device over WiFi:
   open PC Transfer on the device and type the address it shows (like 192.168.1.42),
   or just press Enter to skip and copy the "videos" folder onto the SD card yourself.
   Sending is slow (about 2 minutes for every 1 minute of video).

   Only download videos you're allowed to (your own, or ones the site lets you save).
