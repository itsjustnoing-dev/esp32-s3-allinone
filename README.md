# ESP32-S3 All-in-One

A handheld "everything" device built on an **ESP32-S3 N16R8** with an ILI9341 screen (XPT2046 touch), a joystick,
buttons, an ES7148 DAC + PAM8403 speaker amplifier and a second **ESP32-S3-CAM** board on link wires
(camera + SD card).

**New main board (December 2026): Waveshare ESP32-P4-NANO.** The same programs, built from the same source in `p4/`.
It has its own SD slot, microphone, sound chip and amplifier. Wiring: [pinning_p4.txt](pinning_p4.txt).
Extra on this board: MP4 videos (H.264 "baseline" + AAC, made by the converter in `sd/`), M4A songs, Voice Recorder,
Sound Show, Tuner, Loud Bird (steer with your voice) and Time-lapse. DOOM runs too (`p4/doom`: the same game, with a small bridge). Not ported yet: Wolfenstein 3D, Retro Games, the Bluetooth phone remote.

## Programs (each in its own flash partition)

| Folder | What |
|---|---|
| `allinone/bootmenu` | **Boot Manager** (factory): phone-style home screen, Settings, hardware tests (incl. Pin check), password lock, Jokes |
| `allinone/games` | **Games + Studio**: Chess, Reversi, Sudoku, Whack-a-Mole, Blocks, Snake, Sorcery Clash, Block World... and Paint, music makers, Dice & Coin... |
| `allinone/station` | **Station**: Weather, AI chat, Timers (stopwatch / timer / focus / alarm), Files, Browser, Terminal |
| `music` | **Media Player**: MP3 / WAV / FLAC / MIDI (SoundFont), MJPEG videos (+ MP4 on the P4), pictures |
| `brain` | **AI Brain**: a program on your computer (YOLO eyes + chat with pictures and files) that the device uses over WiFi |
| `doom/retro-go` | **DOOM** (retro-go prboom-go, with SoundFont music and our start screen) |
| `camboard` | firmware for the ESP32-S3-CAM helper board (camera + SD over the link) |
| `allinone/common` | shared code: link protocol, settings, test mode |

## Build and flash

Needs ESP-IDF 5.3.2.

```powershell
powershell -ExecutionPolicy Bypass -File allinone\allinone.ps1 build boot|games|station|player|doom|cam
powershell -ExecutionPolicy Bypass -File allinone\allinone.ps1 flash COM5 boot|games|station|player|doom
```

The ESP32-P4-NANO needs ESP-IDF 5.5.6 (in `esp-idf-p4`):

```powershell
powershell -ExecutionPolicy Bypass -File p4\p4.ps1 build boot|games|station|player
powershell -ExecutionPolicy Bypass -File p4\p4.ps1 flash COM25 boot|games|station|player|soundfont
```

On Windows, for the P4: **`Check wires.bat`** shows live which wires are connected, and dragging songs / videos / pictures onto
**`Send to SD.bat`** copies them to the SD card over the USB cable (about 120 KB/s, never overwrites).

The look of all programs comes from `allinone/common/gfx.c` (smooth shapes + "glass"), `theme.c` (colors) and the Rubik font
(`common/fonts`, SIL Open Font License).

Not in this repository: ESP-IDF, build folders, videos / songs / WAD files (they go on the SD card).
