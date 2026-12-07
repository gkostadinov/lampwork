# Smoke, the ESP-Mosaico's on-board check (README.md): Spin on the board through lampwork_board_esp_mosaico.
cmake_minimum_required(VERSION 3.22)
# The board's settings (the glue's sdkconfig.defaults), then the app's own: its partition table.
if(NOT SDKCONFIG_DEFAULTS)
    set(SDKCONFIG_DEFAULTS "../../sdkconfig.defaults;sdkconfig.defaults")
endif()
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lampwork_esp_mosaico_smoke)
