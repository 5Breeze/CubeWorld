#include "app_settings.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#define SETTINGS_NAMESPACE "srv_cfg"
#define SETTINGS_KEY       "settings"
#define SETTINGS_MAGIC     0x4252494EU /* BRIN */
#define SETTINGS_VERSION   1U

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    app_settings_t value;
} stored_settings_t;

static app_settings_t s_settings;
static SemaphoreHandle_t s_mutex;

static void set_defaults(app_settings_t *settings)
{
    memset(settings, 0, sizeof(*settings));
    settings->lights_enabled = true;
    settings->buzzer_enabled = true;
    settings->whitelist_enabled = false;
    settings->max_players = APP_MAX_PLAYERS_HARD;
}

static void sanitize(app_settings_t *settings)
{
    settings->wifi_ssid[APP_WIFI_SSID_MAX] = '\0';
    settings->wifi_password[APP_WIFI_PASSWORD_MAX] = '\0';
    settings->whitelist[APP_WHITELIST_TEXT_MAX] = '\0';
    if (settings->max_players < 1) {
        settings->max_players = 1;
    } else if (settings->max_players > APP_MAX_PLAYERS_HARD) {
        settings->max_players = APP_MAX_PLAYERS_HARD;
    }
}

static esp_err_t write_locked(const app_settings_t *settings)
{
    stored_settings_t stored = {
        .magic = SETTINGS_MAGIC,
        .version = SETTINGS_VERSION,
        .size = sizeof(app_settings_t),
        .value = *settings,
    };

    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(handle, SETTINGS_KEY, &stored, sizeof(stored));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t app_settings_init(void)
{
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    app_settings_t loaded;
    set_defaults(&loaded);
    bool loaded_from_nvs = false;

    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_OK) {
        stored_settings_t stored;
        size_t size = sizeof(stored);
        err = nvs_get_blob(handle, SETTINGS_KEY, &stored, &size);
        nvs_close(handle);
        if (err == ESP_OK && size == sizeof(stored) &&
            stored.magic == SETTINGS_MAGIC &&
            stored.version == SETTINGS_VERSION &&
            stored.size == sizeof(app_settings_t)) {
            loaded = stored.value;
            loaded_from_nvs = true;
        }
    }

    sanitize(&loaded);
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_settings = loaded;
    xSemaphoreGive(s_mutex);

    if (!loaded_from_nvs) {
        return write_locked(&loaded);
    }
    return ESP_OK;
}

void app_settings_get(app_settings_t *out)
{
    if (out == NULL) {
        return;
    }
    if (s_mutex == NULL) {
        set_defaults(out);
        return;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *out = s_settings;
    xSemaphoreGive(s_mutex);
}

esp_err_t app_settings_save(const app_settings_t *settings)
{
    if (settings == NULL || s_mutex == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    app_settings_t clean = *settings;
    sanitize(&clean);

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    esp_err_t err = write_locked(&clean);
    if (err == ESP_OK) {
        s_settings = clean;
    }
    xSemaphoreGive(s_mutex);
    return err;
}

esp_err_t app_settings_set_lights_enabled(bool enabled)
{
    if (s_mutex == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    app_settings_t updated = s_settings;
    updated.lights_enabled = enabled;
    esp_err_t err = write_locked(&updated);
    if (err == ESP_OK) {
        s_settings = updated;
    }
    xSemaphoreGive(s_mutex);
    return err;
}

esp_err_t app_settings_set_buzzer_enabled(bool enabled)
{
    if (s_mutex == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    app_settings_t updated = s_settings;
    updated.buzzer_enabled = enabled;
    esp_err_t err = write_locked(&updated);
    if (err == ESP_OK) {
        s_settings = updated;
    }
    xSemaphoreGive(s_mutex);
    return err;
}

static bool is_separator(char c)
{
    return c == ',' || c == ';' || c == '\n' || c == '\r' ||
           c == '\t' || c == ' ';
}

static bool token_equals_username(const char *token, size_t token_len,
                                  const char *username)
{
    size_t username_len = strlen(username);
    if (token_len != username_len) {
        return false;
    }
    for (size_t i = 0; i < token_len; ++i) {
        unsigned char a = (unsigned char)token[i];
        unsigned char b = (unsigned char)username[i];
        if (tolower(a) != tolower(b)) {
            return false;
        }
    }
    return true;
}

bool app_settings_username_allowed(const char *username)
{
    if (username == NULL || username[0] == '\0') {
        return false;
    }

    app_settings_t settings;
    app_settings_get(&settings);
    if (!settings.whitelist_enabled) {
        return true;
    }

    const char *cursor = settings.whitelist;
    while (*cursor != '\0') {
        while (*cursor != '\0' && is_separator(*cursor)) {
            ++cursor;
        }
        const char *start = cursor;
        while (*cursor != '\0' && !is_separator(*cursor)) {
            ++cursor;
        }
        if (cursor > start &&
            token_equals_username(start, (size_t)(cursor - start), username)) {
            return true;
        }
    }
    return false;
}
