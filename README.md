# ESP32-S3 All-in-One

A handheld "everything" device built on an **ESP32-S3 N16R8** with an ILI9341 screen (XPT2046 touch), a joystick,
buttons, an ES7148 DAC + PAM8403 speaker amplifier and a second **ESP32-S3-CAM** board on link wires
(camera + SD card).

## Programs (each in its own flash partition)

| Folder | What |
|---|---|
| `allinone/bootmenu` | **Boot Manager** (factory): phone-style home screen, Settings, hardware tests (incl. Pin check), password lock, Jokes |
| `allinone/games` | **Games + Studio**: Chess, Reversi, Sudoku, Whack-a-Mole, Blocks, Snake, Sorcery Clash, Block World... and Paint, music makers, Dice & Coin... |
| `allinone/station` | **Station**: Weather, AI chat, Timers (stopwatch / timer / focus / alarm), Files, Browser, Terminal |
| `music` | **Media Player**: MP3 / WAV / MIDI (SoundFont), MJPEG videos, pictures |
| `doom/retro-go` | **DOOM** (retro-go prboom-go, with SoundFont music and our start screen) |
| `camboard` | firmware for the ESP32-S3-CAM helper board (camera + SD over the link) |
| `allinone/common` | shared code: link protocol, settings, IR remote, test mode |

## Build and flash

Needs ESP-IDF 5.3.2.

```powershell
powershell -ExecutionPolicy Bypass -File allinone\allinone.ps1 build boot|games|station|player|doom|cam
powershell -ExecutionPolicy Bypass -File allinone\allinone.ps1 flash COM5 boot|games|station|player|doom
```

Not in this repository: ESP-IDF, build folders, videos / songs / WAD files (they go on the SD card).
