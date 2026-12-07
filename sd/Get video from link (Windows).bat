@echo off
rem Double-click me: paste a video link, it gets downloaded, converted and sent to the ESP32 Media Player over WiFi.
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0get-video-from-link.ps1"
