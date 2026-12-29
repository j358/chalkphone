/*
 * 3x4 matrix keypad. Each column is driven low in turn (open-drain) and the rows, pulled up,
 * are read: a pressed key pulls its row low while its column is driven.
 *
 * The keypad's pin order is C2 R1 C1 R4 C3 R3 R2, the usual "phone-style" 3x4 layout (found with a
 * pin-pair probe, 2026-10-25). Its pins 1..7 go to seven GPIOs:
 *   layout 0: GPIO 5 6 7 15 16 17 18   (phone 1; phone 2 until 2026-11-13)
 *   layout 1: GPIO 40 39 38 37 36 35 0 (phone 3, soldered in reverse order; decoded 2026-11-09 from a
 *             1-to-# press test). GPIO 35-37 are the octal PSRAM's pins: usable only while PSRAM
 *             stays disabled (CONFIG_SPIRAM off). GPIO 0 (the BOOT strap) is row 2's input: safe,
 *             because no column is driven at reset, so a held key can't pull it low.
 *   layout 2: GPIO 46 3 8 18 17 16 15  (phone 2 from 2026-11-13, rewired). GPIO 46 and 3 are straps
 *             (download mode with GPIO 0, JTAG source): 46 is a column and 3 a row, and neither is
 *             driven at reset.
 * At start each column is driven low and read back, and each idle row read, to catch a dead line.
 */
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "keypad.h"

static const char *TAG = "keypad";

static const gpio_num_t COLS_BY_LAYOUT[KEYPAD_LAYOUTS][3] = {   // left to right: keypad pins 3, 1, 5
    { 7, 5, 16 },
    { 38, 40, 36 },
    { 8, 46, 17 },
};
static const gpio_num_t ROWS_BY_LAYOUT[KEYPAD_LAYOUTS][4] = {   // top to bottom: keypad pins 2, 7, 6, 4
    { 6, 18, 17, 15 },
    { 39, 0, 35, 37 },
    { 3, 15, 16, 18 },
};
static const gpio_num_t *COLS, *ROWS;
static const char KEYS[4][3] = {
    { '1', '2', '3' },
    { '4', '5', '6' },
    { '7', '8', '9' },
    { '*', '0', '#' },
};
#define SCAN_MS     10
#define SETTLE_US   20

static keypad_cb_t s_cb;

/* Bit (row * 3 + col) set: that key is down. */
static uint16_t scan(void)
{
    uint16_t down = 0;
    for (int c = 0; c < 3; c++) {
        gpio_set_level(COLS[c], 0);
        esp_rom_delay_us(SETTLE_US);
        for (int r = 0; r < 4; r++) {
            if (gpio_get_level(ROWS[r]) == 0) {
                down |= 1 << (r * 3 + c);
            }
        }
        gpio_set_level(COLS[c], 1);
    }
    return down;
}

// Verifies: DS-PHN-004 (call-controls) [FR-PHN-007] (3x4 matrix scan, two-scan debounce)
static void keypad_task(void *arg)
{
    uint16_t prev = 0, stable = 0;
    const uint16_t star = 1 << (3 * 3 + 0);    // row 4, column 1
    int64_t star_at = 0;
    bool star_long = false;
    while (true) {
        uint16_t now = scan();
        if (now == prev && now != stable) {     // two equal scans 10 ms apart: debounced
            uint16_t pressed = now & ~stable;
            for (int k = 0; k < 12; k++) {
                if (pressed & (1 << k)) {
                    char key = KEYS[k / 3][k % 3];
                    if (key == '*') {
                        star_at = esp_timer_get_time();
                        star_long = false;
                    }
                    ESP_LOGI(TAG, "Key %c", key);
                    if (s_cb) {
                        s_cb(key);
                    }
                }
            }
            stable = now;
        }
        // Verifies: DS-PHN-004 (call-controls) [FR-CAL-010] (holding * is the long press, as on the phone button)
        if ((stable & star) && !star_long && esp_timer_get_time() - star_at >= KEYPAD_LONG_MS * 1000LL) {
            star_long = true;
            ESP_LOGI(TAG, "Key * held");
            if (s_cb) {
                s_cb(KEYPAD_LONG_STAR);
            }
        }
        prev = now;
        vTaskDelay(pdMS_TO_TICKS(SCAN_MS));
    }
}

/* A column that won't go low, or a row low with no key pressed, is a wiring fault (or a pin in use). */
static void self_test(void)
{
    bool ok = true;
    for (int c = 0; c < 3; c++) {
        gpio_set_level(COLS[c], 0);
        esp_rom_delay_us(SETTLE_US);
        if (gpio_get_level(COLS[c]) != 0) {
            ESP_LOGE(TAG, "Column %d (GPIO %d) won't go low", c + 1, COLS[c]);
            ok = false;
        }
        gpio_set_level(COLS[c], 1);
        esp_rom_delay_us(SETTLE_US);
        if (gpio_get_level(COLS[c]) != 1) {
            ESP_LOGE(TAG, "Column %d (GPIO %d) stuck low", c + 1, COLS[c]);
            ok = false;
        }
    }
    for (int r = 0; r < 4; r++) {
        if (gpio_get_level(ROWS[r]) != 1) {
            ESP_LOGE(TAG, "Row %d (GPIO %d) low with no column driven", r + 1, ROWS[r]);
            ok = false;
        }
    }
    if (ok) {
        ESP_LOGI(TAG, "Self-test passed: every column drives, every row idles high");
    }
}

bool keypad_uses_gpio(int layout, int gpio)
{
    if (layout < 0 || layout >= KEYPAD_LAYOUTS) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        if ((i < 3 && COLS_BY_LAYOUT[layout][i] == gpio) || ROWS_BY_LAYOUT[layout][i] == gpio) {
            return true;
        }
    }
    return false;
}

void keypad_start(int layout, keypad_cb_t cb)
{
    s_cb = cb;
    if (layout < 0 || layout >= KEYPAD_LAYOUTS) {
        ESP_LOGE(TAG, "No keypad layout %d; using 0", layout);
        layout = 0;
    }
    COLS = COLS_BY_LAYOUT[layout];
    ROWS = ROWS_BY_LAYOUT[layout];
    ESP_LOGI(TAG, "Layout %d: columns GPIO %d %d %d, rows GPIO %d %d %d %d", layout,
             COLS[0], COLS[1], COLS[2], ROWS[0], ROWS[1], ROWS[2], ROWS[3]);
    uint64_t cols = 0, rows = 0;
    for (int c = 0; c < 3; c++) {
        cols |= 1ULL << COLS[c];
    }
    for (int r = 0; r < 4; r++) {
        rows |= 1ULL << ROWS[r];
    }
    const gpio_config_t col_io = {
        .pin_bit_mask = cols,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,  // open-drain: two pressed keys can't short driven pins
                                            // (input too, for the self-test's read-back)
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    const gpio_config_t row_io = {
        .pin_bit_mask = rows,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&col_io);
    gpio_config(&row_io);
    for (int c = 0; c < 3; c++) {
        gpio_set_level(COLS[c], 1);
    }
    self_test();
    xTaskCreate(keypad_task, "keypad", 3072, NULL, 3, NULL);
}
