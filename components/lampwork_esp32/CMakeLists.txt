# The Lampwork ESP32 runtime: runs one lampwork::Game on an ESP32 (lampwork_esp32.h). The engine comes through the
# component manager (idf_component.yml: gkostadinov/lampwork, a public requirement); a build without the manager
# finds it as the component named lampwork.
set(requires esp_lcd)
if(DEFINED ENV{IDF_COMPONENT_MANAGER} AND "$ENV{IDF_COMPONENT_MANAGER}" STREQUAL "0")
    list(APPEND requires lampwork)
endif()

idf_component_register(
    SRCS src/run.cpp src/present.cpp src/audio_out.cpp src/input.cpp src/store.cpp src/log_defer.cpp src/prof.cpp
         src/selfcheck.cpp
    INCLUDE_DIRS include
    PRIV_INCLUDE_DIRS src
    REQUIRES ${requires}
    PRIV_REQUIRES esp_driver_gpio esp_driver_tsens esp_timer esp_hw_support heap log freertos nvs_flash)

# Strict on this component's own sources only: the engine and ESP-IDF keep their own flags. (ESP-IDF passes these
# too, with exceptions for its own headers' sake, such as -Wno-unused-parameter and -Wno-sign-compare, which stay; the
# runtime's sources are also kept clean of those, checked with them on.)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
