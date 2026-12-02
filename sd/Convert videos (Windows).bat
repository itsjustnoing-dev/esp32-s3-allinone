@echo off
rem Double-click me: turns the videos in VIDEO-IN into videos the ESP32 Media Player plays (in the "videos" folder).
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0convert-videos.ps1"
