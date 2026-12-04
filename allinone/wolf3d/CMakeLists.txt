# Wolfenstein 3D for the all-in-one ESP32-S3 (Wolf4SDL + the ESP32 port by jkirsons/wolf4sdl, with a new
# screen / buttons / sound layer for this board). Game files: SD card, folder wolf3d (shareware *.WL1).
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(wolf3d)
