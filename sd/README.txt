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
