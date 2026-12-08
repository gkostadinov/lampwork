# Lampwork's examples on a board (README.md): the desktop examples, built from the same sources, on the ESP32 runtime
# and the board the target names. The board's settings (its glue's sdkconfig.defaults) come first, then the app's own
# (sdkconfig.defaults, or the list given with -D SDKCONFIG_DEFAULTS, and sdkconfig.defaults.<target>, which ESP-IDF
# adds by itself: the board's partition table).
cmake_minimum_required(VERSION 3.22)
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# The board by target (IDF_TARGET is known once project.cmake is in). main/idf_component.yml brings the same glue by
# the same rule, and main/main.cpp brings it up.
if(IDF_TARGET STREQUAL "esp32s31")
    set(lampwork_board "${CMAKE_CURRENT_LIST_DIR}/../../../boards/lampwork_board_esp_mosaico")
elseif(IDF_TARGET STREQUAL "esp32s3")
    set(lampwork_board "${CMAKE_CURRENT_LIST_DIR}/../../../boards/lampwork_board_esp_box_3")
else()
    message(FATAL_ERROR "Lampwork games: no board for ${IDF_TARGET}. The boards are: esp32s31, the ESP-Mosaico "
            "(boards/lampwork_board_esp_mosaico); esp32s3, the ESP32-S3-BOX-3 (boards/lampwork_board_esp_box_3, "
            "written but not built yet). Set one of those targets (idf.py --preview set-target esp32s31), or write "
            "glue for your board (boards/README.md) and add it to CMakeLists.txt, main/idf_component.yml and "
            "main/main.cpp. The bench (../bench) runs headless on any target.")
endif()
if(NOT SDKCONFIG_DEFAULTS)
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults")
endif()
list(PREPEND SDKCONFIG_DEFAULTS "${lampwork_board}/sdkconfig.defaults")
# Built for the ESP-Mosaico's own installer (sdkconfig.mosaico_iris in the list: README.md): the installer's settings
# (boards/lampwork_mosaico_iris) go just before that overlay, which turns the option on and names the app on USB.
set(lampwork_at 0)
foreach(lampwork_file IN LISTS SDKCONFIG_DEFAULTS)
    get_filename_component(lampwork_name "${lampwork_file}" NAME)
    if(lampwork_name STREQUAL "sdkconfig.mosaico_iris")
        list(INSERT SDKCONFIG_DEFAULTS ${lampwork_at}
             "${CMAKE_CURRENT_LIST_DIR}/../../../boards/lampwork_mosaico_iris/sdkconfig.defaults")
        break()
    endif()
    math(EXPR lampwork_at "${lampwork_at} + 1")
endforeach()

project(lampwork_games)
