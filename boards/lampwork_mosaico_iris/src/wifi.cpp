// SPDX-License-Identifier: Apache-2.0
// join_wifi(): the station on the network Vibe Mode's shared settings name, in the order the board's own apps bring
// it up. The password is read into a stack buffer, handed to Wi-Fi (which keeps it in RAM only: WIFI_STORAGE_RAM)
// and wiped; it is never logged or written anywhere.
#include <string.h>

#include <atomic>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "internal.h"
#include "lampwork_mosaico_iris.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace lampwork::esp32::mosaico_iris {
namespace {
const char *TAG = "lw_iris";
constexpr int64_t REJOIN_US = 2000000;  // after a drop, joined again this much later

struct {
    std::atomic<bool> up{false};
    bool joined = false;
    bool clock = false;          // SNTP wanted, and not started yet (sys_evt only, after join_wifi())
    esp_timer_handle_t rejoin = nullptr;
} N;

// Vibe Mode's shared settings: 1..32 bytes of name; a password empty (an open network), 8..63 printable characters
// or 64 hex digits (as Vibe Mode takes them). The board's sysmeta partition, read only.
struct Credentials {
    char ssid[33];
    char password[65];
};

bool password_ok(const char *p)
{
    const size_t n = strlen(p);
    if (n == 0) {
        return true;
    }
    if (n < 8 || n > 64) {
        return false;
    }
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(p[i]);
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (n == 64 ? !hex : (c < 0x20 || c > 0x7e)) {
            return false;
        }
    }
    return true;
}

esp_err_t read_credentials(Credentials *c)
{
    mbedtls_platform_zeroize(c, sizeof(*c));
    esp_err_t err = nvs_flash_init_partition("sysmeta");
    nvs_handle_t h;
    if (err == ESP_OK) {
        err = nvs_open_from_partition("sysmeta", "shared", NVS_READONLY, &h);
    }
    if (err != ESP_OK) {
        return err;
    }
    size_t n = sizeof c->ssid;
    err = nvs_get_str(h, "wifi_ssid", c->ssid, &n);
    if (err == ESP_OK) {
        n = sizeof c->password;
        err = nvs_get_str(h, "wifi_password", c->password, &n);
    }
    nvs_close(h);
    if (err == ESP_OK && (!c->ssid[0] || !password_ok(c->password))) {
        err = ESP_ERR_INVALID_ARG;
    }
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(c, sizeof(*c));  // (never half a pair)
    }
    return err;
}

void rejoin(void *)
{
    esp_wifi_connect();
}

void on_event(void *, esp_event_base_t base, int32_t id, void *)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        N.up = false;
        esp_timer_stop(N.rejoin);  // (not running: an error, harmless)
        esp_timer_start_once(N.rejoin, REJOIN_US);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        N.up = true;
        ESP_LOGI(TAG, "on the network");
        if (N.clock) {
            N.clock = false;
            esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            const esp_err_t err = esp_netif_sntp_init(&sntp);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "the clock isn't set: SNTP didn't start (%s)", esp_err_to_name(err));
            }
        }
    }
}
}  // namespace

bool wifi_joined()
{
    return N.joined;
}

bool wifi_up()
{
    return N.up;
}

esp_err_t join_wifi(bool clock)
{
    if (N.joined) {
        return ESP_ERR_INVALID_STATE;
    }
    Credentials c;
    esp_err_t err = read_credentials(&c);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "no Wi-Fi network in Vibe Mode's settings (%s): ESP-Iris over USB only", esp_err_to_name(err));
        return ESP_ERR_NOT_FOUND;
    }
    wifi_config_t config = {};
    memcpy(config.sta.ssid, c.ssid, strnlen(c.ssid, sizeof config.sta.ssid));
    memcpy(config.sta.password, c.password, strnlen(c.password, sizeof config.sta.password));
    mbedtls_platform_zeroize(&c, sizeof c);
    err = esp_netif_init();
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {  // (either may be up already: the app's)
        err = esp_event_loop_create_default();
    }
    if (err == ESP_ERR_INVALID_STATE) {
        err = ESP_OK;
    }
    if (err == ESP_OK && !esp_netif_get_handle_from_ifkey("WIFI_STA_DEF") && !esp_netif_create_default_wifi_sta()) {
        err = ESP_ERR_NO_MEM;
    }
    esp_timer_create_args_t timer = {};
    timer.callback = rejoin;
    timer.name = "lw_iris_wifi";
    if (err == ESP_OK) {
        err = esp_timer_create(&timer, &N.rejoin);
    }
    if (err == ESP_OK) {
        // Wi-Fi's own warnings and errors only, as in Ridgeback: its driver says a few dozen lines as it starts and
        // joins, which would crowd ESP-Iris's log ring before the installer reads it. (An app wanting them sets the
        // "wifi" tag's level again after this call.)
        esp_log_level_set("wifi", ESP_LOG_WARN);
        const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
        err = esp_wifi_init(&init);
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_storage(WIFI_STORAGE_RAM);  // (the password stays out of flash)
    }
    if (err == ESP_OK) {
        N.clock = clock;
        err = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_event, nullptr);
    }
    if (err == ESP_OK) {
        err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, nullptr);
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_STA, &config);
    }
    mbedtls_platform_zeroize(&config, sizeof config);
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_ps(WIFI_PS_NONE);  // (the ESP32-S31 drops connections with power save on)
    }
    if (err == ESP_OK) {
        err = esp_wifi_connect();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi didn't start: %s (ESP-Iris over USB only)", esp_err_to_name(err));
        return err;
    }
    N.joined = true;
    ESP_LOGI(TAG, "joining Vibe Mode's Wi-Fi network");
    return ESP_OK;
}

}  // namespace lampwork::esp32::mosaico_iris
