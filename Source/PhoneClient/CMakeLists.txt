cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Only pull in what main needs (also avoids building unrelated IDF components).
set(COMPONENTS main)
project(chalkphone)
