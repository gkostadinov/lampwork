# Lampwork's board glue for ESP-Mosaico (lampwork_board_esp_mosaico.h). The runtime (gkostadinov/lampwork_esp32, a
# public requirement: the header hands out its Board) and the board's BSP (esp-mosaico-bsp) come through the component
# manager (idf_component.yml); a build without the manager finds them as the components of those names.
set(requires)
set(priv_requires esp_lcd esp_driver_i2c esp_timer log)
if(DEFINED ENV{IDF_COMPONENT_MANAGER} AND "$ENV{IDF_COMPONENT_MANAGER}" STREQUAL "0")
    list(APPEND requires lampwork_esp32)
    list(APPEND priv_requires esp-mosaico-bsp)
endif()

idf_component_register(
    SRCS src/esp_mosaico.cpp
    INCLUDE_DIRS include
    REQUIRES ${requires}
    PRIV_REQUIRES ${priv_requires})

# Strict on this component's own sources only (as the runtime's).
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
