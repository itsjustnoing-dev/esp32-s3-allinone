VIDEOS FOR THE ESP32 MEDIA PLAYER
=================================

1. Drop any videos (MP4, MOV, MKV, AVI, WEBM...) into the VIDEO-IN folder.

2. Run the converter:
     Windows : double-click  "Convert videos (Windows).bat"
     Mac     : double-click  "Convert videos (Mac).command"   (first time: right-click > Open)
     Linux   : bash convert-videos.sh

   The first time it may ask to install ffmpeg (free, it does the converting). Say yes.

3. The results go into the "videos" folder:  NAME.mjpeg (the picture) + NAME.mp3 (the sound).
   Copy the "videos" folder onto the SD card, into its main folder.

   Tip: you can also copy this whole folder (VIDEO-IN + the converter files) onto the SD card
   and run the converter there: the videos then go straight into the SD card's videos folder.

In the Media Player: Videos. While a video plays:
     left / right       = jump back / forward
     click              = pause
     up / down          = volume
     SELECT             = speed (0.2x ... 2x)
     START              = next video
     tap or drag the time bar = go to that spot


GET A VIDEO FROM A LINK (YouTube, TikTok, ...) - Windows
=========================================================

1. On the device open  PC Transfer  (the PC and the device must be on the same WiFi).
2. Double-click  "Get video from link (Windows).bat".
   The first time it downloads a free helper (yt-dlp) and asks for the device address
   that PC Transfer shows (like 192.168.1.42). It remembers it.
3. Paste a link and press Enter. It downloads, converts and sends the video to the device.
   Then open Media Player > Videos. Paste the next link, or press Enter to stop.

   - You can also drag a video file from your PC into the window instead of a link.
   - Type  address  to change the device address.
   - Sending is slow (about 2 minutes for every 1 minute of video), so short videos are best.
   - If the device isn't found, the video stays in the "videos" folder: copy it to the SD card.
   - Only download videos you're allowed to (your own, or ones the site lets you save).
