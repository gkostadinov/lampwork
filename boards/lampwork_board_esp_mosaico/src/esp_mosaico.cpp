// SPDX-License-Identifier: Apache-2.0
// See lampwork_board_esp_mosaico.h. Adapted from Ridgeback's board app (its display, speaker and input start-up and
// its battery read): the same BSP calls in the same order, handed to the runtime as a Board's handles and callbacks.
#include "lampwork_board_esp_mosaico.h"

#include <algorithm>

#include "bsp/esp_mosaico.h"
#include "driver/i2c_master.h"
#include "esp_codec_dev.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

namespace lampwork::esp32::esp_mosaico {
namespace {
const char *TAG = "lw_mosaico";
// The codec's own output level, fixed: the runtime's volume scales the mix instead (Ridgeback's level).
constexpr int CODEC_VOLUME = 80;
// The IMU's ranges as init() starts it (the BSP's defaults), and what a count is worth in each.
constexpr uint8_t ACCEL_RANGE = BMI2_ACC_RANGE_4G, GYRO_RANGE = BMI2_GYR_RANGE_2000;
constexpr float ACCEL_G = 4.f / 32768, GYRO_DPS = 2000.f / 32768;
// The battery gauge (BQ27220): its Temperature() standard command, 0.1 K a count. A standard command only reads; the
// BSP's own gauge start-up writes a battery profile, which this leaves to the app.
constexpr uint8_t GAUGE_TEMPERATURE = 0x06;
constexpr int GAUGE_TIMEOUT_MS = 50;

struct {
    bool up = false;
    Board board;  // as init() filled it in, and what it returned
    esp_err_t result = ESP_OK;
    esp_codec_dev_handle_t speaker = nullptr;
    esp_lcd_touch_handle_t touch = nullptr;
    struct bmi2_dev *imu = nullptr;
    i2c_master_dev_handle_t gauge = nullptr;
    bool motor = false;
    esp_timer_handle_t motor_off = nullptr;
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
    esp_codec_dev_close(G.speaker);  // (the codec and its amplifier powered down between sounds)
}

// ---- The panel (the runtime's sender, once the frame going out has gone) ---------------------------------------------

void set_brightness(void *, int percent)
{
    bsp_display_brightness_set(std::clamp(percent, 0, 100));  // (the CO5300's brightness command, on the panel's link)
}

// ---- Input (the runtime's input reader, 100 times a second) ----------------------------------------------------------

esp_err_t read_touch(void *, Touch *out)
{
    const esp_err_t got = esp_lcd_touch_read_data(G.touch);
    if (got != ESP_OK) {
        return got;  // (ESP_ERR_NOT_FINISHED: the controller had no new report; the runtime keeps the fingers a while)
    }
    esp_lcd_touch_point_data_t p[2] = {};
    uint8_t n = 0;
    if (esp_lcd_touch_get_data(G.touch, p, &n, 2) == ESP_OK) {
        out->n = std::min<int>(n, 2);
        for (int f = 0; f < out->n; ++f) {
            out->x[f] = int16_t(p[f].x), out->y[f] = int16_t(p[f].y);
        }
    }
    return ESP_OK;
}

esp_err_t read_motion(void *, Motion *out)
{
    // One read of both sensors (the BSP's accel and gyro getters read the pair once each): half the I2C time.
    struct bmi2_sens_data d = {};
    if (bmi2_get_sensor_data(&d, G.imu) != BMI2_OK) {
        return ESP_FAIL;
    }
    out->accel[0] = float(d.acc.x) * ACCEL_G, out->accel[1] = float(d.acc.y) * ACCEL_G, out->accel[2] = float(d.acc.z) * ACCEL_G;
    out->gyro[0] = float(d.gyr.x) * GYRO_DPS, out->gyro[1] = float(d.gyr.y) * GYRO_DPS, out->gyro[2] = float(d.gyr.z) * GYRO_DPS;
    return ESP_OK;
}

// ---- The battery (the game task, every two seconds, with heat easing on) ---------------------------------------------

bool battery_c(void *, float *celsius)
{
    const uint8_t reg = GAUGE_TEMPERATURE;
    uint8_t b[2] = {};
    if (i2c_master_transmit_receive(G.gauge, &reg, 1, b, 2, GAUGE_TIMEOUT_MS) != ESP_OK) {
        return false;
    }
    *celsius = float(uint16_t(b[0] | b[1] << 8)) / 10.f - 273.15f;
    return true;
}

bool gauge_start()
{
    i2c_master_bus_handle_t bus = bsp_i2c_init() == ESP_OK ? bsp_i2c_get_handle() : nullptr;
    i2c_device_config_t dc = {};
    dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dc.device_address = BSP_BATTERY_I2C_ADDR;
    dc.scl_speed_hz = 100000;
    if (!bus || i2c_master_bus_add_device(bus, &dc, &G.gauge) != ESP_OK) {
        G.gauge = nullptr;
        return false;
    }
    float c = 0;
    if (!battery_c(nullptr, &c)) {  // (a gauge that doesn't answer now is left out, and off the bus)
        i2c_master_bus_rm_device(G.gauge);
        G.gauge = nullptr;
        return false;
    }
    return true;
}

// ---- The motor -----------------------------------------------------------------------------------------------------

void motor_stop(void *)
{
    bsp_motor_set_strength(0);
}

bool motor_start()
{
    esp_timer_create_args_t args = {};
    args.callback = motor_stop;
    args.dispatch_method = ESP_TIMER_TASK;
    args.name = "lw_motor";
    if (bsp_motor_init() != ESP_OK || esp_timer_create(&args, &G.motor_off) != ESP_OK) {
        return false;
    }
    return bsp_motor_set_strength(0) == ESP_OK;  // (a strength, not bsp_motor_set(true): that is 100 %)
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
    b.name = "ESP-Mosaico";
    // The speaker first: its I2S DMA buffers and the codec's driver come out of internal RAM.
    if (options.speaker) {
        G.speaker = bsp_audio_codec_speaker_init();
        if (G.speaker) {
            b.audio_open = audio_open, b.audio_write = audio_write, b.audio_close = audio_close;
            b.audio_channels = 2;
        } else {
            ESP_LOGW(TAG, "the speaker didn't come up");
        }
    }
    // The panel at its native rotation (the frame is written down its rows, as the panel scans), switched on.
    bsp_display_config_t config = BSP_DISPLAY_DEFAULT_CONFIG();
    config.rotation = BSP_DISPLAY_ROTATE_0;
    esp_lcd_panel_handle_t panel = nullptr;
    esp_err_t panel_err = bsp_display_new(&config, &panel);
    esp_lcd_panel_io_handle_t io = panel_err == ESP_OK ? bsp_display_get_panel_io() : nullptr;
    if (panel_err == ESP_OK && (!panel || !io)) {
        panel_err = ESP_ERR_INVALID_STATE;
    }
    if (panel_err == ESP_OK) {
        esp_lcd_panel_disp_on_off(panel, true);
        bsp_display_brightness_set(std::clamp(options.brightness, 0, 100));
        b.panel = panel, b.panel_io = io;
        b.width = BSP_LCD_H_RES, b.height = BSP_LCD_V_RES;
        b.scale = 2;          // 240 -> 480
        b.swap_bytes = true;  // (QSPI: RGB565 high byte first)
        b.chunk_rows = 16;    // two DMA chunks of 480 x 16 pixels, 15 KB each
#if CONFIG_BSP_CO5300_ENABLE_TE
        b.te_gpio = BSP_LCD_TE;
#else
        b.te_gpio = -1;  // (the BSP built without the panel's TE output: frames go out as the game hands them over)
#endif
        b.set_brightness = set_brightness;
    } else {
        ESP_LOGE(TAG, "the panel didn't come up: %s", esp_err_to_name(panel_err));
    }
    if (options.touch) {
        if (bsp_touch_new(BSP_DISPLAY_ROTATE_0, &G.touch) == ESP_OK && G.touch) {
            b.read_touch = read_touch;
        } else {
            G.touch = nullptr;
            ESP_LOGW(TAG, "the touch panel didn't come up");
        }
    }
    if (options.imu) {
        bsp_imu_config_t imu = BSP_IMU_CONFIG_DEFAULT();
        imu.accel_range = ACCEL_RANGE, imu.gyro_range = GYRO_RANGE;
        if (bsp_imu_init() == ESP_OK && bsp_imu_start(&imu) == ESP_OK && (G.imu = bsp_imu_get_handle()) != nullptr) {
            b.read_motion = read_motion;
            b.imu_map = 8;  // x to the screen's right, y up it, z out of the glass
        } else {
            ESP_LOGW(TAG, "the IMU didn't come up");
        }
    }
    if (options.battery) {
        if (gauge_start()) {
            b.battery_c = battery_c;
        } else {
            ESP_LOGW(TAG, "the battery gauge doesn't answer: heat easing goes by the chip alone");
        }
    }
    if (options.motor) {
        G.motor = motor_start();
        if (!G.motor) {
            ESP_LOGW(TAG, "the motor didn't come up");
        }
    }
    ESP_LOGI(TAG, "up:%s%s%s%s%s%s%s", part(b.panel, " panel"), part(b.te_gpio >= 0, " (TE)"), part(b.audio_write, " speaker"),
             part(b.read_touch, " touch"), part(b.read_motion, " IMU"), part(b.battery_c, " battery"), part(G.motor, " motor"));
    G.board = b, G.result = panel_err;
    *board = b;
    return panel_err;
}

void motor(int percent)
{
    if (!G.motor) {
        return;
    }
    esp_timer_stop(G.motor_off);  // (a buzz going: this replaces it)
    bsp_motor_set_strength(uint8_t(std::clamp(percent, 0, 100)));
}

void buzz(int percent, int ms)
{
    if (!G.motor || percent <= 0 || ms <= 0) {
        return;
    }
    esp_timer_stop(G.motor_off);
    bsp_motor_set_strength(uint8_t(std::clamp(percent, 0, 100)));
    esp_timer_start_once(G.motor_off, uint64_t(ms) * 1000);
}

}  // namespace lampwork::esp32::esp_mosaico
