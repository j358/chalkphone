#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "led_strip.h"
#include "led.h"

static const char *TAG = "led";
static led_strip_handle_t s_strip;
static SemaphoreHandle_t s_lock;

void led_init(int gpio)
{
    s_lock = xSemaphoreCreateMutex();
    const led_strip_config_t strip_cfg = {
        .strip_gpio_num = gpio,
        .max_leds = 1,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    const led_strip_rmt_config_t rmt_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
    };
    if (led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &s_strip) != ESP_OK) {
        ESP_LOGW(TAG, "RGB LED init failed; continuing without it");
        s_strip = NULL;
    }
}

void led_set(led_color_t c)
{
    if (!s_strip) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    led_strip_set_pixel(s_strip, 0, c.r, c.g, c.b);
    led_strip_refresh(s_strip);
    xSemaphoreGive(s_lock);
}
