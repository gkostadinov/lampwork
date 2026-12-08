# Lampwork's bench (README.md): fixed scenes run back to back on the ESP32 runtime's game task, a JSON line each. On
# the board the target names, or headless on any target. The board's settings (its glue's sdkconfig.defaults) come
# first when there is one, then the bench's own (sdkconfig.defaults, or the list given with -D SDKCONFIG_DEFAULTS, and
# sdkconfig.defaults.<target>, which ESP-IDF adds by itself: the board's partition table).
cmake_minimum_required(VERSION 3.22)
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# The board by target (IDF_TARGET is known once project.cmake is in). main/idf_component.yml brings the same glue by
# the same rule. Any other target runs headless (main/Kconfig.projbuild).
set(lampwork_board "")
if(IDF_TARGET STREQUAL "esp32s31")
    set(lampwork_board "${CMAKE_CURRENT_LIST_DIR}/../../../boards/lampwork_board_esp_mosaico")
elseif(IDF_TARGET STREQUAL "esp32s3")
    set(lampwork_board "${CMAKE_CURRENT_LIST_DIR}/../../../boards/lampwork_board_esp_box_3")
endif()
if(NOT SDKCONFIG_DEFAULTS)
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults")
endif()
if(lampwork_board)
    list(PREPEND SDKCONFIG_DEFAULTS "${lampwork_board}/sdkconfig.defaults")
endif()

project(lampwork_bench)
