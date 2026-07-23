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

typedef struct {
    bool lights_enabled;
    bool buzzer_enabled;
    bool whitelist_enabled;
    uint8_t max_players;
    char wifi_ssid[APP_WIFI_SSID_MAX + 1];
    char wifi_password[APP_WIFI_PASSWORD_MAX + 1];
    char whitelist[APP_WHITELIST_TEXT_MAX + 1];
} app_settings_t;

esp_err_t app_settings_init(void);
void app_settings_get(app_settings_t *out);
esp_err_t app_settings_save(const app_settings_t *settings);
esp_err_t app_settings_set_lights_enabled(bool enabled);
esp_err_t app_settings_set_buzzer_enabled(bool enabled);
bool app_settings_username_allowed(const char *username);
