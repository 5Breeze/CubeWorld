#include "status_led.h"

#include <math.h>
#include <string.h>

#include "app_settings.h"
#include "board_pins.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define LED_RMT_RESOLUTION_HZ 20000000U
#define LED_REFRESH_MS        80U

static const char *TAG = "status_led";
static rmt_channel_handle_t s_channel;
static rmt_encoder_handle_t s_encoder;
static volatile bool s_ap_mode;
static volatile uint8_t s_player_count;

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} rgb_t;

static uint8_t scale_u8(uint8_t value, uint8_t brightness)
{
    return (uint8_t)(((uint16_t)value * brightness) / 255U);
}

static rgb_t hsv_to_rgb(uint16_t hue, uint8_t saturation, uint8_t value)
{
    const uint8_t region = (uint8_t)((hue / 60U) % 6U);
    const uint16_t remainder = (uint16_t)((hue % 60U) * 255U / 60U);
    const uint8_t p = (uint8_t)((uint16_t)value * (255U - saturation) / 255U);
    const uint8_t q = (uint8_t)((uint16_t)value *
                                (255U - ((uint16_t)saturation * remainder / 255U)) / 255U);
    const uint8_t t = (uint8_t)((uint16_t)value *
                                (255U - ((uint16_t)saturation * (255U - remainder) / 255U)) / 255U);
    switch (region) {
        case 0: return (rgb_t){value, t, p};
        case 1: return (rgb_t){q, value, p};
        case 2: return (rgb_t){p, value, t};
        case 3: return (rgb_t){p, q, value};
        case 4: return (rgb_t){t, p, value};
        default: return (rgb_t){value, p, q};
    }
}

static rgb_t player_color(uint8_t players, uint8_t max_players)
{
    if (players == 0) {
        return (rgb_t){0, 0, 48};
    }
    if (max_players < 2) {
        return (rgb_t){96, 0, 0};
    }
    const uint8_t capped = players > max_players ? max_players : players;
    const uint16_t numerator = (uint16_t)(capped - 1U) * 255U;
    const uint8_t ratio = (uint8_t)(numerator / (uint16_t)(max_players - 1U));
    return (rgb_t){
        .r = scale_u8(96, ratio),
        .g = scale_u8(96, (uint8_t)(255U - ratio)),
        .b = 0,
    };
}

static void transmit_pixels(const rgb_t pixels[BOARD_STATUS_LED_COUNT])
{
    uint8_t grb[BOARD_STATUS_LED_COUNT * 3U];
    for (size_t i = 0; i < BOARD_STATUS_LED_COUNT; ++i) {
        grb[i * 3U + 0U] = pixels[i].g;
        grb[i * 3U + 1U] = pixels[i].r;
        grb[i * 3U + 2U] = pixels[i].b;
    }
    const rmt_transmit_config_t tx_cfg = {
        .loop_count = 0,
        .flags = { .eot_level = 0 },
    };
    esp_err_t err = rmt_transmit(s_channel, s_encoder, grb, sizeof(grb), &tx_cfg);
    if (err == ESP_OK) {
        err = rmt_tx_wait_all_done(s_channel, 20);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "RMT transmit failed: %s", esp_err_to_name(err));
    }
}

static void led_task(void *argument)
{
    (void)argument;
    uint16_t phase = 0;
    rgb_t pixels[BOARD_STATUS_LED_COUNT];

    while (true) {
        app_settings_t settings;
        app_settings_get(&settings);

        if (s_ap_mode) {
            for (size_t i = 0; i < BOARD_STATUS_LED_COUNT; ++i) {
                uint16_t hue = (uint16_t)((phase + i * (360U / BOARD_STATUS_LED_COUNT)) % 360U);
                pixels[i] = hsv_to_rgb(hue, 255, 38);
            }
            phase = (uint16_t)((phase + 4U) % 360U);
        } else if (!settings.lights_enabled) {
            memset(pixels, 0, sizeof(pixels));
        } else {
            rgb_t color = player_color(s_player_count, settings.max_players);
            for (size_t i = 0; i < BOARD_STATUS_LED_COUNT; ++i) {
                pixels[i] = color;
            }
        }

        transmit_pixels(pixels);
        vTaskDelay(pdMS_TO_TICKS(LED_REFRESH_MS));
    }
}

esp_err_t status_led_init(void)
{
    const rmt_tx_channel_config_t channel_cfg = {
        .gpio_num = BOARD_LED_DATA,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = LED_RMT_RESOLUTION_HZ,
        .mem_block_symbols = 64,
        .trans_queue_depth = 2,
        .intr_priority = 0,
        .flags = {
            .invert_out = 0,
            .with_dma = 0,
            .io_loop_back = 0,
            .io_od_mode = 0,
        },
    };
    esp_err_t err = rmt_new_tx_channel(&channel_cfg, &s_channel);
    if (err != ESP_OK) {
        return err;
    }

    const rmt_bytes_encoder_config_t encoder_cfg = {
        .bit0 = {
            .level0 = 1,
            .duration0 = 7,   /* 0.35 us */
            .level1 = 0,
            .duration1 = 18,  /* 0.90 us */
        },
        .bit1 = {
            .level0 = 1,
            .duration0 = 14,  /* 0.70 us */
            .level1 = 0,
            .duration1 = 11,  /* 0.55 us */
        },
        .flags = { .msb_first = 1 },
    };
    err = rmt_new_bytes_encoder(&encoder_cfg, &s_encoder);
    if (err != ESP_OK) {
        return err;
    }
    err = rmt_enable(s_channel);
    if (err != ESP_OK) {
        return err;
    }

    BaseType_t created = xTaskCreate(led_task, "status_led", 4096, NULL, 4, NULL);
    if (created != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "initialized %d addressable LEDs on GPIO%d",
             BOARD_STATUS_LED_COUNT, BOARD_LED_DATA);
    return ESP_OK;
}

void status_led_set_ap_mode(bool enabled)
{
    s_ap_mode = enabled;
}

void status_led_set_player_count(uint8_t count)
{
    s_player_count = count;
}
