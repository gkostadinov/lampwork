// SPDX-License-Identifier: Apache-2.0
// The presenter: the game's frame onto the panel, through two small DMA chunks in internal RAM, never a panel-sized
// buffer. The sender task makes each chunk's panel rows from the frame (doubled at 2x, dimmed rows, the app's shade
// and HUD rows, the panel's byte order) while the other chunk is on its way out.
//
// Tear-free with a TE pin: a frame starts going out just behind the panel's scan. At 40 MHz QSPI a 480 x 480 frame
// takes about 23 ms against a 16.7 ms refresh: the scan overtakes the write (and shows the old frame, whole), then
// the write finishes before the next scan reaches each row (which shows the new one, whole). The panel stays at its
// native rotation so that the write runs down the rows as the scan does. That caps the glass at every other refresh
// (30 frames a second). Without a TE pin, frames go out as the game task's esp_timer pacing hands them over.
#include <string.h>

#include <algorithm>
#include <atomic>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/gpio_ll.h"
#include "internal.h"
#include "sdkconfig.h"

namespace lampwork::esp32::present {
namespace {
const char *TAG = "lw_present";
constexpr size_t FRAME_BYTES = size_t(W) * H * sizeof(uint16_t);
static_assert(W % 2 == 0, "the frame's rows go out two pixels to a word: an even width");
constexpr int SENDER_STACK = 4096;
// A chunk takes about 1 ms to go out: one still going after this long means the panel's link has stalled.
constexpr int STALL_MS = 500;

struct State {
    esp_lcd_panel_handle_t panel = nullptr;
    esp_lcd_panel_io_handle_t io = nullptr;
    int pw = 0, ph = 0;            // the panel
    int scale = 1, x0 = 0, y0 = 0;  // the frame on it
    int fw = W, fh = H;            // the frame's window on the panel (W, H times scale)
    int rows = 8;                  // frame rows a chunk carries
    bool swap = true;
    int dim = 32;                  // a doubled frame's odd rows
    RowShade shade = nullptr;
    RowHook hook = nullptr;
    void *ctx = nullptr;           // the app's (Config::ctx)
    void (*set_brightness)(void *ctx, int percent) = nullptr;
    void *board_ctx = nullptr;
    uint16_t *frame[2] = {};       // what the sender reads (PSRAM where there is any)
    uint16_t *render = nullptr;    // the game draws here when it is set (internal RAM: copied to frame[] at show())
    uint16_t *chunk[2] = {};       // the DMA chunks (internal)
    size_t chunk_bytes = 0;
    uint16_t *column = nullptr;    // a transposed frame's row, gathered (internal)
    int back = 0;                  // the frame the game draws into
    const uint16_t *src = nullptr; // the frame going out
    bool src_transposed = false;
    SemaphoreHandle_t job = nullptr, frame_done = nullptr, chunk_done = nullptr, scan = nullptr, link = nullptr;
    SemaphoreHandle_t woken = nullptr;  // (the sender's rest)
    esp_timer_handle_t timer = nullptr;
    bool started = false;           // start() went through
    bool io_hooked = false;         // the IO's transfer-done callback is ours
    bool te_hooked = false;         // the TE pin's handler is in the GPIO service
    std::atomic<bool> busy{false};
    // The last frame's send (0: given up). The sender writes it before it clears busy; show() reads it once busy is
    // clear, before it hands the next frame over.
    uint32_t last_send_us = 0;
    // The chunks' transfers, oldest first (the sender's own). The panel's IO finishes them in the order they were
    // queued, so each transfer-done is the oldest one's; a chunk is never filled while its transfer is in flight.
    bool in_flight[2] = {};
    int flight[2] = {};
    int flights = 0;
    bool stalled = false;           // a transfer outlasted STALL_MS: frames are given up until it is done
    uint32_t given_up = 0;
    // The TE pin, timed in its interrupt (32-bit microseconds: read whole on a 32-bit core; differences wrap right).
    int te = -1;
    bool te_off = false;  // no edge ever came: the sender stopped waiting for one
    int te_misses = 0;
    volatile bool rose = false, fell = false;
    volatile uint32_t last_rise = 0, last_fall = 0, high_us = 0, low_us = 0, scan_start = 0, period_us = 16667;
    volatile uint32_t edges = 0;
    // stats since the last take
    portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    uint32_t sent = 0, shown = 0;
    int64_t send_total = 0, send_worst = 0, wait_total = 0;
    // The frame shown last, for copy_shown() on another task, in one word: a count of the frames shown times 4, plus 2
    // when it was drawn transposed, plus which of frame[] it is (0: none shown yet). A frame is drawn over only once
    // the one after it is shown, so a copy made while the word stood still is whole.
    std::atomic<uint32_t> shown_word{0};
} P;

// TE marks the panel's vertical blanking. The shorter of its two phases is the blank; the edge that ends it is where
// the panel starts scanning from the top. Safe with the cache off: the GPIO service this lands in may have been
// installed with ESP_INTR_FLAG_IRAM before start() (a BSP's button does that), and then it runs while flash is
// written. So the pin is read through the inline HAL (gpio_get_level is in flash unless GPIO_CTRL_FUNC_IN_IRAM),
// and the rest is P (internal RAM), esp_timer_get_time and the semaphore's give, all in IRAM.
void IRAM_ATTR te_isr(void *)
{
    const uint32_t now = uint32_t(esp_timer_get_time());
    const bool high = gpio_ll_get_level(&GPIO, uint32_t(P.te)) != 0;
    P.edges = P.edges + 1;
    if (high) {
        if (P.fell) {
            P.low_us = now - P.last_fall;
        }
        if (P.rose) {
            P.period_us = now - P.last_rise;
        }
        P.last_rise = now;
        P.rose = true;
    } else {
        if (P.rose) {
            P.high_us = now - P.last_rise;
        }
        P.last_fall = now;
        P.fell = true;
    }
    const bool blank_is_high = !P.low_us || !P.high_us || P.high_us <= P.low_us;
    if (high != blank_is_high) {  // this edge ends the blank: the scan starts
        P.scan_start = now;
        BaseType_t woke = pdFALSE;
        xSemaphoreGiveFromISR(P.scan, &woke);
        if (woke) {
            portYIELD_FROM_ISR();
        }
    }
}

// A DMA chunk has gone out: it may be filled again.
bool IRAM_ATTR chunk_sent(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *)
{
    BaseType_t woke = pdFALSE;
    xSemaphoreGiveFromISR(P.chunk_done, &woke);
    return woke == pdTRUE;
}

void timer_done(void *)
{
    xSemaphoreGive(P.woken);
}

// frame[which] is the one shown now (the game task's alone). The word moves before the game can draw over the one
// shown before: the store publishes the frame's pixels, and the fence keeps the next frame's writes behind it, for
// copy_shown() on the other core.
void mark_shown(int which, bool transposed)
{
    uint32_t count = (P.shown_word.load(std::memory_order_relaxed) & ~3u) + 4;
    if (count == 0) {
        count = 4;  // (after 2^30 frames: never the "none shown yet" word)
    }
    P.shown_word.store(count | uint32_t(transposed) << 1 | uint32_t(which), std::memory_order_seq_cst);
    std::atomic_thread_fence(std::memory_order_seq_cst);
}

// Sleeps (esp_timer: not the tick's 1 or 10 ms steps) to about 300 us before target, spins the rest.
void wait_until(int64_t target)
{
    int64_t left = target - esp_timer_get_time();
    if (left > 1500 && esp_timer_start_once(P.timer, uint64_t(left - 300)) == ESP_OK) {
        xSemaphoreTake(P.woken, portMAX_DELAY);
        left = target - esp_timer_get_time();
    }
    if (left > 0) {
        esp_rom_delay_us(uint32_t(left));
    }
}

// Waits for the next refresh and for its scan to pass the frame's first rows: the write then follows the scan down.
void follow_scan()
{
    if (P.te < 0 || P.te_off) {
        return;
    }
    xSemaphoreTake(P.scan, 0);  // (a stale edge)
    if (xSemaphoreTake(P.scan, pdMS_TO_TICKS(40)) != pdTRUE) {
        if (++P.te_misses >= 3 && P.edges == 0) {
            P.te_off = true;
            ESP_LOGW(TAG, "no edge on the TE pin (GPIO %d): frames go out unsynchronised", P.te);
        }
        return;  // (no TE this time: now)
    }
    P.te_misses = 0;
    const int64_t period = std::clamp<int64_t>(int64_t(P.period_us), 8000, 40000);
    const int64_t now = esp_timer_get_time();
    const int64_t scan0 = now - int64_t(uint32_t(uint32_t(now) - P.scan_start));
    wait_until(scan0 + int64_t(P.y0) * period / std::max(1, P.ph) + 400);
}

// RGB565 at k/32 of its brightness (k 0..32), in one multiply: the channels spread apart in a word.
__attribute__((always_inline)) inline uint32_t dim565(uint32_t c, uint32_t k)
{
    uint32_t x = (c | c << 16) & 0x07E0F81Fu;
    x = (x * k >> 5) & 0x07E0F81Fu;
    return (x | x >> 16) & 0xFFFFu;
}

__attribute__((always_inline)) inline uint32_t swap16(uint32_t c)
{
    return (c << 8 | c >> 8) & 0xFFFFu;
}

// One frame row as a panel row twice its width, at k/32 brightness, in the panel's byte order: two panel pixels to a
// word. (In IRAM, as the rest of the sender's per-pixel work: the sender must make a chunk in less time than the
// panel takes to receive one, about 0.8 ms for 16 rows of 480 pixels.)
IRAM_ATTR void row_x2(uint16_t *out, const uint16_t *s, int k)
{
    uint32_t *d = reinterpret_cast<uint32_t *>(out);
    if (k >= 32) {
        if (P.swap) {
            for (int x = 0; x < W; ++x) {
                const uint32_t c = swap16(s[x]);
                d[x] = c | c << 16;
            }
        } else {
            for (int x = 0; x < W; ++x) {
                const uint32_t c = s[x];
                d[x] = c | c << 16;
            }
        }
        return;
    }
    const uint32_t kk = uint32_t(std::max(k, 0));
    if (P.swap) {
        for (int x = 0; x < W; ++x) {
            const uint32_t c = swap16(dim565(s[x], kk));
            d[x] = c | c << 16;
        }
    } else {
        for (int x = 0; x < W; ++x) {
            const uint32_t c = dim565(s[x], kk);
            d[x] = c | c << 16;
        }
    }
}

// One frame row as it is, at k/32 brightness, in the panel's byte order: two pixels to a word.
IRAM_ATTR void row_x1(uint16_t *out, const uint16_t *s, int k)
{
    uint32_t *d = reinterpret_cast<uint32_t *>(out);
    const uint32_t kk = uint32_t(std::clamp(k, 0, 32));
    for (int x = 0; x < W; x += 2) {
        uint32_t a = s[x], b = s[x + 1];
        if (kk < 32) {
            a = dim565(a, kk), b = dim565(b, kk);
        }
        if (P.swap) {
            a = swap16(a), b = swap16(b);
        }
        d[x >> 1] = a | b << 16;  // (little-endian: the left pixel first)
    }
}

// How bright the game shows on panel row y of the frame (k: the row's own, 32 or the dimmed rows').
IRAM_ATTR int shade_at(int y, int k)
{
    return P.shade ? (k * std::clamp(P.shade(P.ctx, y), 0, 32)) >> 5 : k;
}

// rows frame rows from row r into a chunk: scale x rows panel rows of the frame's window, each with the HUD over it.
// (Never inlined: in the sender it would run from flash, row_x1 and shade_at with it.)
IRAM_ATTR NOINLINE_ATTR void fill(uint16_t *dst, const uint16_t *src, int r, int rows, bool transposed)
{
    const int fw = P.fw;
    for (int k = 0; k < rows; ++k) {
        const int fy = r + k;
        const uint16_t *s = src + size_t(fy) * W;
        if (transposed) {  // (drawn column by column: the row gathered first)
            uint16_t *g = P.column;
            for (int x = 0; x < W; ++x) {
                g[x] = src[size_t(x) * H + fy];
            }
            s = g;
        }
        uint16_t *out = dst + size_t(k) * P.scale * fw;
        if (P.scale == 2) {
            const int y = 2 * fy, k0 = shade_at(y, 32), k1 = shade_at(y + 1, P.dim);
            uint16_t *out2 = out + fw;
            row_x2(out, s, k0);
            if (k1 == k0) {
                memcpy(out2, out, size_t(fw) * sizeof(uint16_t));
            } else {
                row_x2(out2, s, k1);
            }
            if (P.hook) {  // (after the copy: the HUD differs row to row at the panel's resolution)
                P.hook(P.ctx, y, out, fw);
                P.hook(P.ctx, y + 1, out2, fw);
            }
        } else {
            row_x1(out, s, shade_at(fy, 32));
            if (P.hook) {
                P.hook(P.ctx, fy, out, fw);
            }
        }
    }
}

// Waits for chunk b's transfer, if it has one, to finish (each transfer-done taken is the oldest one's). false: still
// in flight after STALL_MS; the chunk must not be filled.
bool settle(int b)
{
    while (P.in_flight[b]) {
        if (xSemaphoreTake(P.chunk_done, pdMS_TO_TICKS(STALL_MS)) != pdTRUE) {
            return false;
        }
        P.in_flight[P.flight[0]] = false;
        P.flight[0] = P.flight[1];
        --P.flights;
    }
    return true;
}

// Chunk b to the panel's window x0, y0 .. x1, y1 (settled first); with an IO, in flight until its transfer-done.
void send(int b, int x0, int y0, int x1, int y1)
{
    if (esp_lcd_panel_draw_bitmap(P.panel, x0, y0, x1, y1, P.chunk[b]) == ESP_OK && P.io) {
        P.in_flight[b] = true;
        P.flight[P.flights++] = b;
    }
}

// A frame given up on a stalled transfer (said once a stall), or one sent whole (the link back, if it had stalled).
void note_stall(bool now)
{
    if (now) {
        ++P.given_up;
        if (!P.stalled) {
            P.stalled = true;
            ESP_LOGW(TAG, "a DMA chunk still going out after %d ms: frames are given up until it is done", STALL_MS);
        }
    } else if (P.stalled) {
        P.stalled = false;
        ESP_LOGW(TAG, "the panel's link is back (%u frames given up)", unsigned(P.given_up));
        P.given_up = 0;
    }
}

// A part of the panel outside the frame, black: sent once, as the sender starts, a chunk's worth at a time.
void clear(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    const int px = int(P.chunk_bytes / sizeof(uint16_t));
    const int tw = std::min(w, px);
    int th = std::max(1, std::min(h, px / tw));
    if (th > 1) {
        th &= ~1;  // (an even height: some panels take windows only in pairs of rows)
    }
    if (!settle(0)) {
        note_stall(true);
        return;
    }
    memset(P.chunk[0], 0, P.chunk_bytes);
    for (int yy = y; yy < y + h; yy += th) {
        for (int xx = x; xx < x + w; xx += tw) {
            if (!settle(0)) {
                note_stall(true);
                return;
            }
            send(0, xx, yy, std::min(x + w, xx + tw), std::min(y + h, yy + th));
        }
    }
}

void sender(void *)
{
    xSemaphoreTake(P.link, portMAX_DELAY);
    clear(0, 0, P.pw, P.y0);
    clear(0, P.y0 + P.fh, P.pw, P.ph - P.y0 - P.fh);
    clear(0, P.y0, P.x0, P.fh);
    clear(P.x0 + P.fw, P.y0, P.pw - P.x0 - P.fw, P.fh);
    xSemaphoreGive(P.link);
    for (;;) {
        xSemaphoreTake(P.job, portMAX_DELAY);
        xSemaphoreTake(P.link, portMAX_DELAY);  // (a panel command being sent finishes first)
        follow_scan();
        if (P.flights == 0) {
            while (xSemaphoreTake(P.chunk_done, 0) == pdTRUE) {  // (none should be left: none may count as a chunk's)
            }
        }
        const int64_t began = esp_timer_get_time();
        const uint16_t *src = P.src;
        const bool transposed = P.src_transposed;
        bool whole = true;
        for (int r = 0, b = 0; r < H; r += P.rows, b ^= 1) {
            if (!settle(b)) {  // (never filled while its transfer may still be reading it: the frame given up)
                whole = false;
                break;
            }
            const int rows = std::min(P.rows, H - r);
            fill(P.chunk[b], src, r, rows, transposed);
            const int y = P.y0 + r * P.scale;
            send(b, P.x0, y, P.x0 + P.fw, y + rows * P.scale);
        }
        whole = whole && settle(0) && settle(1);  // (the frame is out when its last transfers are done)
        note_stall(!whole);
        P.last_send_us = 0;
        if (whole) {
            const int64_t took = esp_timer_get_time() - began;
            taskENTER_CRITICAL(&P.lock);
            ++P.sent;
            P.send_total += took;
            P.send_worst = std::max(P.send_worst, took);
            taskEXIT_CRITICAL(&P.lock);
            P.last_send_us = uint32_t(took);
        }
        xSemaphoreGive(P.link);
        P.busy = false;
        xSemaphoreGive(P.frame_done);
    }
}

void *frame_alloc(uint32_t caps)
{
    void *p = heap_caps_aligned_calloc(64, 1, FRAME_BYTES, caps);
    return p;
}

// What a failed start() set up, undone: nothing of the presenter's is left allocated or hooked. (The sender is the
// last thing started: when it runs, start() went through.)
void release()
{
    if (P.te_hooked) {
        gpio_isr_handler_remove(gpio_num_t(P.te));
        P.te_hooked = false;
    }
    if (P.io_hooked) {
        esp_lcd_panel_io_callbacks_t none = {};
        esp_lcd_panel_io_register_event_callbacks(P.io, &none, nullptr);
        P.io_hooked = false;
    }
    if (P.timer) {
        esp_timer_delete(P.timer);
        P.timer = nullptr;
    }
    SemaphoreHandle_t *const sems[] = {&P.job, &P.frame_done, &P.chunk_done, &P.scan, &P.link, &P.woken};
    for (SemaphoreHandle_t *s : sems) {
        if (*s) {
            vSemaphoreDelete(*s);
            *s = nullptr;
        }
    }
    for (auto &b : P.frame) {
        heap_caps_free(b);
        b = nullptr;
    }
    for (auto &b : P.chunk) {
        heap_caps_free(b);
        b = nullptr;
    }
    heap_caps_free(P.column);
    P.column = nullptr;
    P.panel = nullptr, P.io = nullptr, P.te = -1;
    P.set_brightness = nullptr, P.board_ctx = nullptr;
}
}  // namespace

esp_err_t place(const Board &board, Layout *out)
{
    *out = Layout{};
    if (!board.panel) {
        return ESP_OK;
    }
    if (board.width <= 0 || board.height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }
    int s = board.scale == 2 ? 2 : 1;
    if (s == 2 && (W * 2 > board.width || H * 2 > board.height)) {
        s = 1;
    }
    if (W * s > board.width || H * s > board.height) {
        return ESP_ERR_INVALID_SIZE;
    }
    out->scale = s;
    out->x0 = ((board.width - W * s) / 2) & ~1;  // (even: some panels take windows only in pairs of columns)
    out->y0 = ((board.height - H * s) / 2) & ~1;
    return ESP_OK;
}

namespace {
// start()'s work: on failure, what it set up is left for release().
esp_err_t setup(const Board &board, const Config &config)
{
    for (auto &f : P.frame) {  // the frames the sender reads
        f = static_cast<uint16_t *>(frame_alloc(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!f) {
            f = static_cast<uint16_t *>(frame_alloc(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        }
        if (!f) {
            ESP_LOGE(TAG, "no memory for the frames (2 x %u bytes)", unsigned(FRAME_BYTES));
            return ESP_ERR_NO_MEM;
        }
    }
    P.set_brightness = board.set_brightness, P.board_ctx = board.ctx;
    if (!board.panel) {
        ESP_LOGI(TAG, "no panel: frames are drawn, not sent");
        return ESP_OK;
    }
    Layout at;
    esp_err_t err = place(board, &at);
    if (err != ESP_OK) {
        return err;
    }
    P.panel = board.panel, P.io = board.panel_io;
    P.pw = board.width, P.ph = board.height;
    P.scale = at.scale, P.x0 = at.x0, P.y0 = at.y0;
    P.fw = W * P.scale, P.fh = H * P.scale;
    P.swap = board.swap_bytes;
    P.dim = std::clamp(config.dim_rows, 0, 32);
    P.shade = config.row_shade, P.hook = config.row_hook, P.ctx = config.ctx;
    const int panel_rows = std::max(P.scale, board.chunk_rows / P.scale * P.scale);
    P.rows = std::min(H, panel_rows / P.scale);
    P.chunk_bytes = (size_t(P.fw) * size_t(P.rows * P.scale) * sizeof(uint16_t) + 63) & ~size_t(63);
    uint32_t dma_caps = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL;
#ifdef MALLOC_CAP_CACHE_ALIGNED
    dma_caps |= MALLOC_CAP_CACHE_ALIGNED;
#endif
    for (auto &c : P.chunk) {
        c = static_cast<uint16_t *>(heap_caps_aligned_calloc(64, 1, P.chunk_bytes, dma_caps));
    }
    P.column = static_cast<uint16_t *>(heap_caps_malloc(size_t(W) * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    P.job = xSemaphoreCreateBinary();
    P.frame_done = xSemaphoreCreateBinary();
    P.chunk_done = xSemaphoreCreateCounting(8, 0);
    P.scan = xSemaphoreCreateBinary();
    P.link = xSemaphoreCreateMutex();
    P.woken = xSemaphoreCreateBinary();
    esp_timer_create_args_t args = {};
    args.callback = timer_done;
    args.dispatch_method = ESP_TIMER_TASK;
    args.name = "lw_send";
    if (!P.chunk[0] || !P.chunk[1] || !P.column || !P.job || !P.frame_done || !P.chunk_done || !P.scan || !P.link || !P.woken ||
            esp_timer_create(&args, &P.timer) != ESP_OK) {
        ESP_LOGE(TAG, "no memory for the DMA chunks (2 x %u bytes, internal) or the sender", unsigned(P.chunk_bytes));
        return ESP_ERR_NO_MEM;
    }
    if (P.io) {
        esp_lcd_panel_io_callbacks_t cbs = {};
        cbs.on_color_trans_done = chunk_sent;
        err = esp_lcd_panel_io_register_event_callbacks(P.io, &cbs, nullptr);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "the panel's transfer-done callback: %s", esp_err_to_name(err));
            return err;
        }
        P.io_hooked = true;
    }
    if (board.te_gpio >= 0) {
        gpio_config_t te = {};
        te.pin_bit_mask = 1ULL << board.te_gpio;
        te.mode = GPIO_MODE_INPUT;
        te.intr_type = GPIO_INTR_ANYEDGE;
        P.te = board.te_gpio;
        err = gpio_config(&te);
        if (err == ESP_OK) {
            err = gpio_install_isr_service(0);
            err = err == ESP_ERR_INVALID_STATE ? ESP_OK : err;  // (installed already)
        }
        if (err == ESP_OK) {
            err = gpio_isr_handler_add(gpio_num_t(P.te), te_isr, nullptr);
            P.te_hooked = err == ESP_OK;
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "the TE pin (GPIO %d): %s; frames go out unsynchronised", P.te, esp_err_to_name(err));
            P.te = -1;
        }
    }
    if (spawn(sender, "lw_send", SENDER_STACK, nullptr, CONFIG_LAMPWORK_ESP32_SENDER_PRIORITY, CONFIG_LAMPWORK_ESP32_SENDER_CORE,
              false) != pdPASS) {
        ESP_LOGE(TAG, "no memory for the sender's task");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "panel %dx%d: the frame %dx%d at %d,%d%s, %s, %s; chunks of %d rows (2 x %u bytes)", P.pw, P.ph, W, H, P.x0, P.y0,
             P.scale == 2 ? " doubled" : "", P.te >= 0 ? "sent behind the TE scan" : "no TE pin", P.swap ? "bytes swapped" : "native bytes",
             P.rows * P.scale, unsigned(P.chunk_bytes));
    return ESP_OK;
}
}  // namespace

esp_err_t start(const Board &board, const Config &config)
{
    const esp_err_t err = setup(board, config);
    if (err == ESP_OK) {
        P.started = true;
    } else {
        release();
    }
    return err;
}

void claim_internal(size_t reserve)
{
    if (P.render || !esp_ptr_external_ram(P.frame[0])) {
        return;  // (claimed already, or the frames are in internal RAM themselves)
    }
    const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (largest >= FRAME_BYTES + reserve) {
        P.render = static_cast<uint16_t *>(frame_alloc(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
    ESP_LOGI(TAG, "drawn in %s (internal RAM's largest block %u bytes; the frame and the reserve %u)", P.render ? "internal RAM" : "PSRAM",
             unsigned(largest), unsigned(FRAME_BYTES + reserve));
}

bool drawn_internal()
{
    return P.render || (P.frame[0] && !esp_ptr_external_ram(P.frame[0]));
}

uint16_t *back()
{
    return P.render ? P.render : P.frame[P.back];
}

Shown show(bool transposed)
{
    Shown out;
    if (!P.panel) {  // (no panel: the frames take turns, as they would going out)
        if (!P.render) {  // (else drawn into the internal frame, never copied out: nothing kept for copy_shown())
            mark_shown(P.back, transposed);
        }
        P.back ^= 1;
        taskENTER_CRITICAL(&P.lock);
        ++P.shown;
        taskEXIT_CRITICAL(&P.lock);
        return out;
    }
    if (P.render) {  // (frame[back] isn't the one going out: show() waited for the one before it)
        memcpy(P.frame[P.back], P.render, FRAME_BYTES);
    }
    const int64_t t0 = esp_timer_get_time();
    while (P.busy) {
        xSemaphoreTake(P.frame_done, pdMS_TO_TICKS(50));  // (the frame before is still going out)
    }
    const int64_t waited = esp_timer_get_time() - t0;
    taskENTER_CRITICAL(&P.lock);
    ++P.shown;
    P.wait_total += waited;
    taskEXIT_CRITICAL(&P.lock);
    out.wait_us = uint32_t(waited);
    out.send_us = P.last_send_us;  // (the frame before's: out, as busy is clear; said once)
    P.last_send_us = 0;
    P.src = P.frame[P.back];
    P.src_transposed = transposed;
    mark_shown(P.back, transposed);
    P.back ^= 1;
    P.busy = true;
    xSemaphoreGive(P.job);
    return out;
}

esp_err_t copy_shown(uint16_t *out)
{
    for (int tries = 0; tries < 3; ++tries) {
        const uint32_t word = P.shown_word.load(std::memory_order_acquire);
        if (word == 0) {
            return !P.panel && P.render ? ESP_ERR_NOT_SUPPORTED : ESP_ERR_INVALID_STATE;
        }
        const uint16_t *src = P.frame[word & 1];
        if (word & 2) {  // (drawn column by column: turned back)
            for (int x = 0; x < W; ++x) {
                for (int y = 0; y < H; ++y) {
                    out[size_t(y) * W + x] = src[size_t(x) * H + y];
                }
            }
        } else {
            memcpy(out, src, FRAME_BYTES);
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);  // (the copy's reads before the word's second look)
        if (P.shown_word.load(std::memory_order_relaxed) == word) {
            return ESP_OK;
        }
    }
    return ESP_ERR_TIMEOUT;
}

void take_stats(Stats *out)
{
    taskENTER_CRITICAL(&P.lock);
    const uint32_t n = P.panel ? P.sent : P.shown;
    out->frames = n;
    out->send_avg_us = P.sent ? uint32_t(P.send_total / P.sent) : 0;
    out->send_worst_us = uint32_t(P.send_worst);
    out->wait_avg_us = P.shown ? uint32_t(P.wait_total / P.shown) : 0;
    P.sent = P.shown = 0, P.send_total = P.send_worst = P.wait_total = 0;
    taskEXIT_CRITICAL(&P.lock);
    out->refresh_us = P.te >= 0 && P.edges > 2 ? P.period_us : 0;
}

void brightness(int percent)
{
    if (!P.started) {
        ESP_LOGW(TAG, "brightness %d%% asked for before start(): until then the board's glue sets it", percent);
        return;
    }
    if (!P.set_brightness) {
        return;
    }
    percent = std::clamp(percent, 0, 100);
    if (!P.link) {
        P.set_brightness(P.board_ctx, percent);
    } else if (xSemaphoreTake(P.link, pdMS_TO_TICKS(250)) == pdTRUE) {
        P.set_brightness(P.board_ctx, percent);
        xSemaphoreGive(P.link);
    } else {
        ESP_LOGW(TAG, "brightness %d%% skipped: the panel stayed busy", percent);
    }
}

int x0()
{
    return P.x0;
}
int y0()
{
    return P.y0;
}
int scale()
{
    return P.scale;
}

}  // namespace lampwork::esp32::present

namespace lampwork::esp32 {
void brightness(int percent)
{
    present::brightness(percent);
}

esp_err_t copy_shown_frame(uint16_t *out)
{
    return out ? present::copy_shown(out) : ESP_ERR_INVALID_ARG;
}
}  // namespace lampwork::esp32
