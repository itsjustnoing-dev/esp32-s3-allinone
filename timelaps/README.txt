Backup of the ESP32-S3-CAM board's time-lapse app ("timelapse_cam", built 12 December 2026), made on 13 December 2026.
camera-full-16MB.bin = everything that was in the board's memory (app + settings, also your WiFi password: don't share it).
Put it back:  powershell -ExecutionPolicy Bypass -File C:\Users\whois\esp\timelaps\restore.ps1 COM22
