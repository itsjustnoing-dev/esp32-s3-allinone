@echo off
title Wire check
powershell -ExecutionPolicy Bypass -File "%~dp0p4\wires.ps1" COM25
pause
