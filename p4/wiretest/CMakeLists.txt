# A small test program for the ESP32-P4-NANO: which wires of the screen / touch / buttons are really connected?
cmake_minimum_required(VERSION 3.16)
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/../sdkconfig.common")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(wiretest)
