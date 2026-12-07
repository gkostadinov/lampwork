# Spin, the build check for lampwork_esp32 (README.md): the runtime and the engine for a target, nothing else.
cmake_minimum_required(VERSION 3.22)
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lampwork_esp32_spin)
