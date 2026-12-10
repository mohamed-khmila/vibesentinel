# ESP-IDF project file. Build the firmware with:  idf.py set-target esp32 build
# The host-side tests and simulator live in host/ and do not need ESP-IDF.
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(vibesentinel)
