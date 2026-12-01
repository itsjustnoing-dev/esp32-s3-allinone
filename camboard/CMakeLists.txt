cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# ESP-DL (the AI library) is made for a newer ESP-IDF that knows MALLOC_CAP_SIMD ("memory for the vector
# instructions"). On ESP-IDF 5.3 that is simply normal 8-bit memory.
idf_build_set_property(COMPILE_DEFINITIONS "MALLOC_CAP_SIMD=MALLOC_CAP_8BIT" APPEND)
project(camboard)
