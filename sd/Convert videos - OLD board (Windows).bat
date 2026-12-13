@echo off
rem Double-click me: the same as "Convert videos", but for the old ESP32-S3 board (.mjpeg + .mp3).
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0convert-videos.ps1" -Old
