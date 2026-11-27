#include "status_led.h"

#include <string.h>

#include "app_settings.h"
#include "board_pins.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define LED_RMT_RESOLUTION_HZ 20000000U
#define LED_REFRESH_MS        80U
#define LED_RMT_DMA_SYMBOLS   256U

_Static_assert(BOARD_STATUS_LED_COUNT * 24U + 1U <= LED_RMT_DMA_SYMBOLS,
               "RMT DMA buffer must hold all WS2812 data and EOF");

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

static uint8_t lerp_u8(uint8_t a, uint8_t b, uint16_t numerator,
                       uint16_t denominator)
{
    if (denominator == 0U || a == b) {
        return a;
    }
    const int32_t delta = (int32_t)b - (int32_t)a;
    const int32_t value = (int32_t)a +
        (delta * (int32_t)numerator + (int32_t)denominator / 2) /
        (int32_t)denominator;
    return (uint8_t)(value < 0 ? 0 : (value > 255 ? 255 : value));
}

static uint16_t lerp_u16(uint16_t a, uint16_t b, uint16_t numerator,
                         uint16_t denominator)
{
    if (denominator == 0U || a == b) {
        return a;
    }
    const int32_t delta = (int32_t)b - (int32_t)a;
    const int32_t value = (int32_t)a +
        (delta * (int32_t)numerator + (int32_t)denominator / 2) /
        (int32_t)denominator;
    return (uint16_t)(value < 0 ? 0 : (value > 65535 ? 65535 : value));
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

static app_led_profile_t interpolate_profile(const app_settings_t *settings,
                                             uint8_t player_count)
{
    const uint8_t count = player_count > APP_MAX_PLAYERS_HARD
                              ? APP_MAX_PLAYERS_HARD : player_count;
    int lower = -1;
    int upper = -1;

    for (int index = (int)count; index >= 0; --index) {
        if (settings->led_profiles[index].defined) {
            lower = index;
            break;
        }
    }
    for (int index = (int)count; index < APP_LED_PROFILE_COUNT; ++index) {
        if (settings->led_profiles[index].defined) {
            upper = index;
            break;
        }
    }

    if (lower < 0 && upper < 0) {
        return (app_led_profile_t) {
            .defined = 1,
            .color_a_b = 48,
            .color_b_b = 48,
            .brightness = 96,
            .period_ms = 2000,
        };
    }
    if (lower < 0) {
        return settings->led_profiles[upper];
    }
    if (upper < 0 || upper == lower) {
        return settings->led_profiles[lower];
    }

    const app_led_profile_t *a = &settings->led_profiles[lower];
    const app_led_profile_t *b = &settings->led_profiles[upper];
    const uint16_t numerator = (uint16_t)((int)count - lower);
    const uint16_t denominator = (uint16_t)(upper - lower);

    app_led_profile_t result = {
        .defined = 1,
        .color_a_r = lerp_u8(a->color_a_r, b->color_a_r,
                             numerator, denominator),
        .color_a_g = lerp_u8(a->color_a_g, b->color_a_g,
                             numerator, denominator),
        .color_a_b = lerp_u8(a->color_a_b, b->color_a_b,
                             numerator, denominator),
        .color_b_r = lerp_u8(a->color_b_r, b->color_b_r,
                             numerator, denominator),
        .color_b_g = lerp_u8(a->color_b_g, b->color_b_g,
                             numerator, denominator),
        .color_b_b = lerp_u8(a->color_b_b, b->color_b_b,
                             numerator, denominator),
        .brightness = lerp_u8(a->brightness, b->brightness,
                              numerator, denominator),
        .wave_strength = lerp_u8(a->wave_strength, b->wave_strength,
                                 numerator, denominator),
        .period_ms = lerp_u16(a->period_ms, b->period_ms,
                              numerator, denominator),
    };
    return result;
}

static rgb_t profile_pixel(const app_led_profile_t *profile,
                           size_t led_index, uint32_t elapsed_ms)
{
    const uint16_t period = profile->period_ms < 250U
                                ? 250U : profile->period_ms;
    const uint8_t time_phase = (uint8_t)(
        ((elapsed_ms % period) * 256ULL) / period);
    const uint8_t spatial_phase = (uint8_t)(
        (led_index * 256U) / BOARD_STATUS_LED_COUNT);
    const uint8_t phase = (uint8_t)(time_phase + spatial_phase);
    const uint8_t triangle = phase < 128U
        ? (uint8_t)(phase * 2U)
        : (uint8_t)((255U - phase) * 2U);
    const uint8_t blend = scale_u8(triangle, profile->wave_strength);

    rgb_t color = {
        .r = lerp_u8(profile->color_a_r, profile->color_b_r, blend, 255U),
        .g = lerp_u8(profile->color_a_g, profile->color_b_g, blend, 255U),
        .b = lerp_u8(profile->color_a_b, profile->color_b_b, blend, 255U),
    };
    color.r = scale_u8(color.r, profile->brightness);
    color.g = scale_u8(color.g, profile->brightness);
    color.b = scale_u8(color.b, profile->brightness);
    return color;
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
    uint16_t ap_phase = 0;
    uint32_t elapsed_ms = 0;
    rgb_t pixels[BOARD_STATUS_LED_COUNT];

    while (true) {
        app_settings_t settings;
        app_settings_get(&settings);

        if (s_ap_mode) {
            for (size_t i = 0; i < BOARD_STATUS_LED_COUNT; ++i) {
                const uint16_t hue = (uint16_t)(
                    (ap_phase + i * (360U / BOARD_STATUS_LED_COUNT)) % 360U);
                pixels[i] = hsv_to_rgb(hue, 255, 38);
            }
            ap_phase = (uint16_t)((ap_phase + 4U) % 360U);
        } else if (!settings.lights_enabled) {
            memset(pixels, 0, sizeof(pixels));
        } else {
            const app_led_profile_t profile =
                interpolate_profile(&settings, s_player_count);
            for (size_t i = 0; i < BOARD_STATUS_LED_COUNT; ++i) {
                pixels[i] = profile_pixel(&profile, i, elapsed_ms);
            }
        }

        transmit_pixels(pixels);
        elapsed_ms += LED_REFRESH_MS;
        vTaskDelay(pdMS_TO_TICKS(LED_REFRESH_MS));
    }
}

esp_err_t status_led_init(void)
{
    const rmt_tx_channel_config_t channel_cfg = {
        .gpio_num = BOARD_LED_DATA,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = LED_RMT_RESOLUTION_HZ,
        /*
         * Nine GRB pixels require 216 symbols.  A whole frame fits in this
         * DMA buffer, so Wi-Fi/server interrupts do not need to refill the
         * RMT FIFO every few pixels.
         */
        .mem_block_symbols = LED_RMT_DMA_SYMBOLS,
        .trans_queue_depth = 2,
        .intr_priority = 2,
        .flags = {
            .invert_out = 0,
            .with_dma = 1,
            .io_loop_back = 0,
            .io_od_mode = 0,
        },
    };
    esp_err_t err = rmt_new_tx_channel(&channel_cfg, &s_channel);
    if (err == ESP_ERR_NO_MEM || err == ESP_ERR_NOT_FOUND ||
        err == ESP_ERR_NOT_SUPPORTED || err == ESP_ERR_INVALID_STATE) {
        /*
         * Keep the light output functional if every DMA channel is already
         * occupied.  In non-DMA mode, use all four RMT memory blocks rather
         * than the previous 64-symbol configuration.
         */
        ESP_LOGW(TAG, "RMT DMA channel unavailable (%s); using 192-symbol "
                 "non-DMA buffer",
                 esp_err_to_name(err));
        rmt_tx_channel_config_t fallback_cfg = channel_cfg;
        fallback_cfg.mem_block_symbols = 192;
        fallback_cfg.intr_priority = 3;
        fallback_cfg.flags.with_dma = 0;
        err = rmt_new_tx_channel(&fallback_cfg, &s_channel);
    }
    if (err != ESP_OK) {
        return err;
    }

    const rmt_bytes_encoder_config_t encoder_cfg = {
        .bit0 = {
            .level0 = 1,
            .duration0 = 8,   /* 0.40 us */
            .level1 = 0,
            .duration1 = 17,  /* 0.85 us */
        },
        .bit1 = {
            .level0 = 1,
            .duration0 = 16,  /* 0.80 us */
            .level1 = 0,
            .duration1 = 9,   /* 0.45 us */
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

    BaseType_t created = xTaskCreate(led_task, "status_led", 6144,
                                     NULL, 4, NULL);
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
