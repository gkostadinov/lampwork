// SPDX-License-Identifier: Apache-2.0
// See lampwork_board_esp_box_3.h. Not built yet: written against esp-bsp's documented API for the ESP32-S3-BOX-3 and
// the icm42670 driver's, without their sources at hand. "unverified" marks each call or value not checked against
// them; the rest (esp_lcd, esp_lcd_touch, esp_codec_dev) is the API the ESP-Mosaico's glue builds against.
#include "lampwork_board_esp_box_3.h"

#include <algorithm>

#include "bsp/esp-bsp.h"  // unverified: esp-bsp's common header, which includes the board's (bsp/esp-box-3.h)
#include "driver/i2c_master.h"
#include "esp_codec_dev.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch.h"
#include "esp_log.h"
#include "icm42670.h"

namespace lampwork::esp32::esp_box_3 {
namespace {
const char *TAG = "lw_box3";
constexpr int PANEL_W = 320, PANEL_H = 240;  // (BSP_LCD_H_RES x BSP_LCD_V_RES, checked against them below)
constexpr int CHUNK_ROWS = 16;               // panel rows a DMA transfer carries
// The codec's own output level, fixed: the runtime's volume scales the mix instead (as on the ESP-Mosaico).
constexpr int CODEC_VOLUME = 80;
// A touch poll that falls between two of the controller's reports can read as no fingers; a lift counts once this
// many polls in a row (10 ms apart) agree. (unverified for this board's controller: harmless where it isn't so)
constexpr int LIFT_POLLS = 2;

struct {
    bool up = false;
    Board board;  // as init() filled it in, and what it returned
    esp_err_t result = ESP_OK;
    esp_codec_dev_handle_t speaker = nullptr;
    esp_lcd_touch_handle_t touch = nullptr;
    int fingers = 0, empty = 0;  // (the input task's: fingers at the last report, empty polls since)
    icm42670_handle_t imu = nullptr;
} G;

// ---- The speaker (the runtime's speaker worker) ---------------------------------------------------------------------

bool audio_open(void *)
{
    esp_codec_dev_sample_info_t format = {};
    format.bits_per_sample = 16;
    format.channel = 2;
    format.sample_rate = 48000;
    if (esp_codec_dev_open(G.speaker, &format) != ESP_CODEC_DEV_OK) {
        return false;
    }
    esp_codec_dev_set_out_vol(G.speaker, CODEC_VOLUME);
    return true;
}

bool audio_write(void *, const int16_t *pcm, int frames)
{
    // (returns once the I2S DMA has taken the block: that paces the worker)
    return esp_codec_dev_write(G.speaker, const_cast<int16_t *>(pcm), frames * 2 * int(sizeof(int16_t))) == ESP_CODEC_DEV_OK;
}

void audio_close(void *)
{
    esp_codec_dev_close(G.speaker);
}

// ---- The panel (the runtime's sender, once the frame going out has gone) ---------------------------------------------

void set_brightness(void *, int percent)
{
    bsp_display_brightness_set(std::clamp(percent, 0, 100));  // unverified: the backlight's PWM duty, 0..100
}

// ---- Input (the runtime's input reader, 100 times a second) ----------------------------------------------------------

esp_err_t read_touch(void *, Touch *out)
{
    const esp_err_t got = esp_lcd_touch_read_data(G.touch);
    if (got != ESP_OK) {
        return got;
    }
    esp_lcd_touch_point_data_t p[2] = {};
    uint8_t n = 0;
    if (esp_lcd_touch_get_data(G.touch, p, &n, 2) != ESP_OK) {
        n = 0;
    }
    if (n == 0 && G.fingers > 0 && ++G.empty < LIFT_POLLS) {
        return ESP_ERR_NOT_FINISHED;  // (the runtime keeps the fingers as they were, for now)
    }
    G.empty = 0;
    out->n = G.fingers = std::min<int>(n, 2);
    for (int f = 0; f < out->n; ++f) {
        out->x[f] = int16_t(p[f].x), out->y[f] = int16_t(p[f].y);
    }
    return ESP_OK;
}

esp_err_t read_motion(void *, Motion *out)
{
    icm42670_value_t a = {}, g = {};  // unverified: g and degrees a second, as floats
    if (icm42670_get_acce_value(G.imu, &a) != ESP_OK || icm42670_get_gyro_value(G.imu, &g) != ESP_OK) {
        return ESP_FAIL;
    }
    out->accel[0] = a.x, out->accel[1] = a.y, out->accel[2] = a.z;
    out->gyro[0] = g.x, out->gyro[1] = g.y, out->gyro[2] = g.z;
    return ESP_OK;
}

// The IMU on the BSP's I2C bus: whichever of its two addresses answers with a device ID, at 4 g and 2000 degrees a
// second, 100 samples a second, both sensors in low-noise mode.
bool imu_start()
{
    // unverified: esp-bsp's bsp_i2c_init() and bsp_i2c_get_handle() (the I2C master bus the BSP's own devices use)
    i2c_master_bus_handle_t bus = bsp_i2c_init() == ESP_OK ? bsp_i2c_get_handle() : nullptr;
    if (!bus) {
        return false;
    }
    const uint8_t addresses[] = {ICM42670_I2C_ADDRESS, ICM42670_I2C_ADDRESS_1};  // unverified: 0x68, then 0x69
    for (const uint8_t address : addresses) {
        uint8_t id = 0;
        // unverified: icm42670 2.x's create (on an I2C master bus) and device ID read
        if (icm42670_create(bus, address, &G.imu) == ESP_OK && G.imu && icm42670_get_deviceid(G.imu, &id) == ESP_OK) {
            break;
        }
        if (G.imu) {
            icm42670_delete(G.imu);
            G.imu = nullptr;
        }
    }
    if (!G.imu) {
        return false;
    }
    icm42670_cfg_t config = {};  // unverified: the driver's config fields and their enums
    config.acce_fs = ACCE_FS_4G;
    config.acce_odr = ACCE_ODR_100HZ;
    config.gyro_fs = GYRO_FS_2000DPS;
    config.gyro_odr = GYRO_ODR_100HZ;
    return icm42670_config(G.imu, &config) == ESP_OK && icm42670_acce_set_pwr(G.imu, ACCE_PWR_LOWNOISE) == ESP_OK &&
           icm42670_gyro_set_pwr(G.imu, GYRO_PWR_LOWNOISE) == ESP_OK;
}

const char *part(bool up, const char *name)
{
    return up ? name : "";
}
}  // namespace

esp_err_t init(Board *board, const Options &options)
{
    if (G.up) {
        *board = G.board;
        return G.result;
    }
    G.up = true;
    Board b;
    b.name = "ESP32-S3-BOX-3";
    // The speaker first: its I2S DMA buffers and the codec's driver come out of internal RAM.
    if (options.speaker) {
        G.speaker = bsp_audio_codec_speaker_init();  // unverified: esp-bsp's speaker helper (the ES8311, its amplifier)
        if (G.speaker) {
            b.audio_open = audio_open, b.audio_write = audio_write, b.audio_close = audio_close;
            b.audio_channels = 2;
        } else {
            ESP_LOGW(TAG, "the speaker didn't come up");
        }
    }
    // The panel, its SPI bus sized for a DMA chunk of whole panel rows. unverified: esp-bsp's bsp_display_config_t
    // (max_transfer_sz) and its three-argument bsp_display_new(), which resets and initialises the panel (finding out
    // which it is) and sets up the backlight's PWM, but switches neither on.
    static_assert(BSP_LCD_H_RES == PANEL_W && BSP_LCD_V_RES == PANEL_H, "the BOX-3's panel: 320 x 240, landscape");
    bsp_display_config_t config = {};
    config.max_transfer_sz = PANEL_W * CHUNK_ROWS * int(sizeof(uint16_t));
    esp_lcd_panel_handle_t panel = nullptr;
    esp_lcd_panel_io_handle_t io = nullptr;
    esp_err_t panel_err = bsp_display_new(&config, &panel, &io);
    if (panel_err == ESP_OK && (!panel || !io)) {
        panel_err = ESP_ERR_INVALID_STATE;
    }
    if (panel_err == ESP_OK) {
        esp_lcd_panel_disp_on_off(panel, true);
        bsp_display_brightness_set(std::clamp(options.brightness, 0, 100));  // (the backlight on)
        b.panel = panel, b.panel_io = io;
        b.width = PANEL_W, b.height = PANEL_H;
        b.scale = 1;          // the 240 x 240 frame centred, as it is
        b.swap_bytes = true;  // (SPI: RGB565 high byte first)
        b.chunk_rows = CHUNK_ROWS;
        b.te_gpio = -1;       // (no TE pin)
        b.set_brightness = set_brightness;
    } else {
        ESP_LOGE(TAG, "the panel didn't come up: %s", esp_err_to_name(panel_err));
    }
    if (options.touch) {
        const bsp_touch_config_t touch = {};  // unverified: esp-bsp's touch config (nothing in it yet)
        if (bsp_touch_new(&touch, &G.touch) == ESP_OK && G.touch) {
            b.read_touch = read_touch;
        } else {
            G.touch = nullptr;
            ESP_LOGW(TAG, "the touch panel didn't come up");
        }
    }
    if (options.imu) {
        if (imu_start()) {
            b.read_motion = read_motion;
            // unverified: the IMU's axes on the board. 8 takes x to the screen's right and y up it; if tilting the
            // board's right side down doesn't steer right, find the map that does (Board::imu_map).
            b.imu_map = 8;
        } else {
            ESP_LOGW(TAG, "the IMU didn't come up");
        }
    }
    ESP_LOGI(TAG, "up:%s%s%s%s", part(b.panel, " panel"), part(b.audio_write, " speaker"), part(b.read_touch, " touch"),
             part(b.read_motion, " IMU"));
    G.board = b, G.result = panel_err;
    *board = b;
    return panel_err;
}

}  // namespace lampwork::esp32::esp_box_3
