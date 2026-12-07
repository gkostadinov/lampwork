# The Lampwork ESP32 runtime: runs one lampwork::Game on an ESP32 (lampwork_esp32.h). The engine comes through the
# component manager (idf_component.yml: gkostadinov/lampwork, a public requirement); a build without the manager
# finds it as the component named lampwork.
set(requires esp_lcd)
if(DEFINED ENV{IDF_COMPONENT_MANAGER} AND "$ENV{IDF_COMPONENT_MANAGER}" STREQUAL "0")
    list(APPEND requires lampwork)
endif()

# The API and the board description so far: the runtime's sources follow.
idf_component_register(
    INCLUDE_DIRS include
    REQUIRES ${requires})
