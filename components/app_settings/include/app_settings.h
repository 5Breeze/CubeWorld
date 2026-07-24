#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifndef APP_MAX_PLAYERS_HARD
#define APP_MAX_PLAYERS_HARD 16
#endif

#define APP_WIFI_SSID_MAX       32
#define APP_WIFI_PASSWORD_MAX   63
#define APP_WHITELIST_TEXT_MAX  512
#define APP_BANLIST_TEXT_MAX    512
#define APP_LED_PROFILE_COUNT   (APP_MAX_PLAYERS_HARD + 1)

/*
 * A numeric lighting profile can be defined for any online-player count.
 * Undefined counts are linearly interpolated between the nearest defined
 * profiles, including both colors, brightness, wave strength and period.
 */
typedef struct {
    uint8_t defined;
    uint8_t color_a_r;
    uint8_t color_a_g;
    uint8_t color_a_b;
    uint8_t color_b_r;
    uint8_t color_b_g;
    uint8_t color_b_b;
    uint8_t brightness;
    uint8_t wave_strength;
    uint16_t period_ms;
} app_led_profile_t;

typedef struct {
    bool lights_enabled;
    bool buzzer_enabled;
    bool whitelist_enabled;
    uint8_t max_players;
    char wifi_ssid[APP_WIFI_SSID_MAX + 1];
    char wifi_password[APP_WIFI_PASSWORD_MAX + 1];
    char whitelist[APP_WHITELIST_TEXT_MAX + 1];
    char banlist[APP_BANLIST_TEXT_MAX + 1];
    app_led_profile_t led_profiles[APP_LED_PROFILE_COUNT];
} app_settings_t;

esp_err_t app_settings_init(void);
void app_settings_get(app_settings_t *out);
esp_err_t app_settings_save(const app_settings_t *settings);
esp_err_t app_settings_set_lights_enabled(bool enabled);
esp_err_t app_settings_set_buzzer_enabled(bool enabled);

/* Ban rules take precedence over the whitelist. Comparisons ignore case. */
bool app_settings_username_banned(const char *username);
bool app_settings_username_allowed(const char *username);
esp_err_t app_settings_set_username_banned(const char *username, bool banned);
