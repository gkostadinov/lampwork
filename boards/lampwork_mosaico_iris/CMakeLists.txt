# Lampwork's ESP-Iris glue for the ESP-Mosaico (lampwork_mosaico_iris.h): an app the board's own installer can put on
# it. ESP-Iris (esp_iris, from the board's utilities repository) and the runtime (gkostadinov/lampwork_esp32) come
# through the component manager (idf_component.yml); a build without the manager finds them as the components of
# those names. Both are private: the header names neither.
set(priv_requires
    app_update bootloader_support esp_app_format esp_event esp_netif esp_partition esp_timer esp_wifi log mbedtls
    nvs_flash spi_flash)
if(DEFINED ENV{IDF_COMPONENT_MANAGER} AND "$ENV{IDF_COMPONENT_MANAGER}" STREQUAL "0")
    list(APPEND priv_requires esp_iris lampwork_esp32)
endif()

idf_component_register(
    SRCS src/mosaico_iris.cpp src/wifi.cpp
    INCLUDE_DIRS include
    PRIV_INCLUDE_DIRS src
    PRIV_REQUIRES ${priv_requires}
    REQUIRED_IDF_TARGETS esp32s31)

# Strict on this component's own sources only (as the runtime's).
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)

# The board's contract for an app, which its installer checks in the build's sdkconfig (and Vibe Mode at boot).
# sdkconfig.defaults sets it, but defaults never change an sdkconfig made before they were listed: stop here, not on
# the board.
# (Each setting's name without CONFIG_, then its value; a bool's is y.)
set(lampwork_mosaico_iris_contract
    ESP_IRIS_FIRMWARE_ROLE 1
    ESP_IRIS_PRODUCT_CONTRACT esp-mosaico/v2
    ESP_IRIS_BOARD_ID esp-mosaico
    ESP_IRIS_LAYOUT_ID mosaico-retained-test-2m-v2
    ESP_IRIS_RECOVERY_ABI 2
    ESP_IRIS_OTA_DEFAULT_VIA_RECOVERY y
    ESP_IRIS_SYSTEM_INVENTORY y
    ESP_IRIS_NVS_PARTITION_NAME sysmeta
    ESP_IRIS_TRANSPORT_USB y
    ESPTOOLPY_FLASHMODE_QIO y)
while(lampwork_mosaico_iris_contract)
    list(POP_FRONT lampwork_mosaico_iris_contract key expected)
    if(NOT "${CONFIG_${key}}" STREQUAL "${expected}")
        message(FATAL_ERROR "lampwork_mosaico_iris: the ESP-Mosaico's installer needs CONFIG_${key}=${expected}, and "
            "this build has \"${CONFIG_${key}}\". List boards/lampwork_mosaico_iris/sdkconfig.defaults in "
            "SDKCONFIG_DEFAULTS (the examples' sdkconfig.mosaico_iris overlay does), then delete the build's sdkconfig "
            "and configure again.")
    endif()
endwhile()
if(CONFIG_ESP_IRIS_OTA)
    message(FATAL_ERROR "lampwork_mosaico_iris: CONFIG_ESP_IRIS_OTA must be off in an app: the board's Recovery "
        "(Vibe Mode) writes the installs")
endif()
