cmake_minimum_required(VERSION 3.16)

# Only build main and what it depends on (skips unused IDF components).
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(audio_loopback)
