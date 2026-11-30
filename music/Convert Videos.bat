@echo off
title Convert videos for the ESP32 Media Player
cd /d "%~dp0"
echo.
echo  Converting videos from:  %~dp0videos_in
echo  Results will be in:      %~dp0videos_out
echo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0convert_videos.ps1"
