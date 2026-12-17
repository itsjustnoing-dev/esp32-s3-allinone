# DOOM for the ESP32-P4-NANO. The game itself is the one of the old board (doom/retro-go/prboom-go);
# components/retro-go is a small bridge to the screen, sound, keypad and SD card of this board.
cmake_minimum_required(VERSION 3.16)
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/../sdkconfig.common;${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(doom)
