#include "app_settings.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#define SETTINGS_NAMESPACE "srv_cfg"
#define SETTINGS_KEY       "settings"
#define SETTINGS_MAGIC     0x4252494EU /* BRIN */
#define SETTINGS_VERSION   2U
#define SETTINGS_VERSION_V1 1U

#define LED_PERIOD_MIN_MS 250U
#define LED_PERIOD_MAX_MS 10000U

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
} stored_header_t;

/* Exact payload used by bundles through v13. */
typedef struct {
    bool lights_enabled;
    bool buzzer_enabled;
    bool whitelist_enabled;
    uint8_t max_players;
    char wifi_ssid[APP_WIFI_SSID_MAX + 1];
    char wifi_password[APP_WIFI_PASSWORD_MAX + 1];
    char whitelist[APP_WHITELIST_TEXT_MAX + 1];
} app_settings_v1_t;

typedef struct {
    stored_header_t header;
    app_settings_t value;
} stored_settings_t;

static app_settings_t s_settings;
static SemaphoreHandle_t s_mutex;

static app_led_profile_t make_profile(uint8_t ar, uint8_t ag, uint8_t ab,
                                      uint8_t br, uint8_t bg, uint8_t bb,
                                      uint8_t brightness,
                                      uint8_t wave_strength,
                                      uint16_t period_ms)
{
    return (app_led_profile_t) {
        .defined = 1,
        .color_a_r = ar,
        .color_a_g = ag,
        .color_a_b = ab,
        .color_b_r = br,
        .color_b_g = bg,
        .color_b_b = bb,
        .brightness = brightness,
        .wave_strength = wave_strength,
        .period_ms = period_ms,
    };
}

static void set_default_profiles(app_settings_t *settings)
{
    memset(settings->led_profiles, 0, sizeof(settings->led_profiles));

    /* Calm blue when empty. */
    settings->led_profiles[0] = make_profile(
        10, 44, 96, 24, 108, 170, 96, 52, 2600);

    /* Friendly green for the first player. */
    settings->led_profiles[1] = make_profile(
        18, 126, 72, 74, 236, 150, 118, 76, 2100);

    /* Warm middle point. */
    settings->led_profiles[8] = make_profile(
        228, 138, 30, 255, 212, 76, 128, 96, 1600);

    /* Urgent red near full capacity. */
    settings->led_profiles[APP_MAX_PLAYERS_HARD] = make_profile(
        214, 34, 46, 255, 106, 54, 142, 128, 1050);
}

static void set_defaults(app_settings_t *settings)
{
    memset(settings, 0, sizeof(*settings));
    settings->lights_enabled = true;
    settings->buzzer_enabled = true;
    settings->whitelist_enabled = false;
    settings->max_players = APP_MAX_PLAYERS_HARD;
    set_default_profiles(settings);
}

static void sanitize(app_settings_t *settings)
{
    settings->wifi_ssid[APP_WIFI_SSID_MAX] = '\0';
    settings->wifi_password[APP_WIFI_PASSWORD_MAX] = '\0';
    settings->whitelist[APP_WHITELIST_TEXT_MAX] = '\0';
    settings->banlist[APP_BANLIST_TEXT_MAX] = '\0';

    if (settings->max_players < 1) {
        settings->max_players = 1;
    } else if (settings->max_players > APP_MAX_PLAYERS_HARD) {
        settings->max_players = APP_MAX_PLAYERS_HARD;
    }

    bool has_profile = false;
    for (size_t index = 0; index < APP_LED_PROFILE_COUNT; ++index) {
        app_led_profile_t *profile = &settings->led_profiles[index];
        profile->defined = profile->defined != 0U;
        if (!profile->defined) {
            continue;
        }
        has_profile = true;
        if (profile->period_ms < LED_PERIOD_MIN_MS) {
            profile->period_ms = LED_PERIOD_MIN_MS;
        } else if (profile->period_ms > LED_PERIOD_MAX_MS) {
            profile->period_ms = LED_PERIOD_MAX_MS;
        }
    }
    if (!has_profile) {
        set_default_profiles(settings);
    }
}

static esp_err_t write_locked(const app_settings_t *settings)
{
    stored_settings_t stored = {
        .header = {
            .magic = SETTINGS_MAGIC,
            .version = SETTINGS_VERSION,
            .size = sizeof(app_settings_t),
        },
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

static void migrate_v1(app_settings_t *destination,
                       const app_settings_v1_t *source)
{
    set_defaults(destination);
    destination->lights_enabled = source->lights_enabled;
    destination->buzzer_enabled = source->buzzer_enabled;
    destination->whitelist_enabled = source->whitelist_enabled;
    destination->max_players = source->max_players;
    memcpy(destination->wifi_ssid, source->wifi_ssid,
           sizeof(source->wifi_ssid));
    memcpy(destination->wifi_password, source->wifi_password,
           sizeof(source->wifi_password));
    memcpy(destination->whitelist, source->whitelist,
           sizeof(source->whitelist));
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
    bool rewrite_current_version = false;

    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_OK) {
        size_t blob_size = 0;
        err = nvs_get_blob(handle, SETTINGS_KEY, NULL, &blob_size);
        if (err == ESP_OK && blob_size >= sizeof(stored_header_t)) {
            uint8_t *blob = malloc(blob_size);
            if (blob != NULL) {
                size_t read_size = blob_size;
                err = nvs_get_blob(handle, SETTINGS_KEY, blob, &read_size);
                if (err == ESP_OK && read_size == blob_size) {
                    stored_header_t header;
                    memcpy(&header, blob, sizeof(header));
                    const size_t expected_blob =
                        sizeof(stored_header_t) + (size_t)header.size;
                    if (header.magic == SETTINGS_MAGIC &&
                        expected_blob == blob_size) {
                        const uint8_t *payload = blob + sizeof(stored_header_t);
                        if (header.version == SETTINGS_VERSION &&
                            header.size == sizeof(app_settings_t)) {
                            memcpy(&loaded, payload, sizeof(loaded));
                            loaded_from_nvs = true;
                        } else if (header.version == SETTINGS_VERSION_V1 &&
                                   header.size == sizeof(app_settings_v1_t)) {
                            app_settings_v1_t previous;
                            memcpy(&previous, payload, sizeof(previous));
                            migrate_v1(&loaded, &previous);
                            loaded_from_nvs = true;
                            rewrite_current_version = true;
                        }
                    }
                }
                free(blob);
            }
        }
        nvs_close(handle);
    }

    sanitize(&loaded);
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_settings = loaded;
    xSemaphoreGive(s_mutex);

    if (!loaded_from_nvs || rewrite_current_version) {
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
    const size_t username_len = strlen(username);
    if (token_len != username_len) {
        return false;
    }
    for (size_t i = 0; i < token_len; ++i) {
        const unsigned char a = (unsigned char)token[i];
        const unsigned char b = (unsigned char)username[i];
        if (tolower(a) != tolower(b)) {
            return false;
        }
    }
    return true;
}

static bool list_contains_username(const char *list, const char *username)
{
    const char *cursor = list;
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

bool app_settings_username_banned(const char *username)
{
    if (username == NULL || username[0] == '\0') {
        return false;
    }
    app_settings_t settings;
    app_settings_get(&settings);
    return list_contains_username(settings.banlist, username);
}

bool app_settings_username_allowed(const char *username)
{
    if (username == NULL || username[0] == '\0') {
        return false;
    }

    app_settings_t settings;
    app_settings_get(&settings);
    if (list_contains_username(settings.banlist, username)) {
        return false;
    }
    if (!settings.whitelist_enabled) {
        return true;
    }
    return list_contains_username(settings.whitelist, username);
}

static bool valid_username_for_list(const char *username)
{
    const size_t length = username == NULL ? 0U : strlen(username);
    if (length == 0U || length > 16U) {
        return false;
    }
    for (size_t index = 0; index < length; ++index) {
        const unsigned char value = (unsigned char)username[index];
        if (!(isalnum(value) || value == '_')) {
            return false;
        }
    }
    return true;
}

static esp_err_t update_banlist(app_settings_t *settings,
                                const char *username, bool banned)
{
    if (!valid_username_for_list(username)) {
        return ESP_ERR_INVALID_ARG;
    }

    char rebuilt[APP_BANLIST_TEXT_MAX + 1] = {0};
    size_t used = 0;
    const char *cursor = settings->banlist;
    bool found = false;

    while (*cursor != '\0') {
        while (*cursor != '\0' && is_separator(*cursor)) {
            ++cursor;
        }
        const char *start = cursor;
        while (*cursor != '\0' && !is_separator(*cursor)) {
            ++cursor;
        }
        const size_t token_len = (size_t)(cursor - start);
        if (token_len == 0U) {
            continue;
        }
        if (token_equals_username(start, token_len, username)) {
            found = true;
            if (!banned) {
                continue;
            }
        }
        if (used != 0U) {
            if (used + 1U >= sizeof(rebuilt)) {
                return ESP_ERR_NO_MEM;
            }
            rebuilt[used++] = '\n';
        }
        if (used + token_len >= sizeof(rebuilt)) {
            return ESP_ERR_NO_MEM;
        }
        memcpy(rebuilt + used, start, token_len);
        used += token_len;
        rebuilt[used] = '\0';
    }

    if (banned && !found) {
        const size_t username_len = strlen(username);
        if (used != 0U) {
            if (used + 1U >= sizeof(rebuilt)) {
                return ESP_ERR_NO_MEM;
            }
            rebuilt[used++] = '\n';
        }
        if (used + username_len >= sizeof(rebuilt)) {
            return ESP_ERR_NO_MEM;
        }
        memcpy(rebuilt + used, username, username_len + 1U);
    }

    strlcpy(settings->banlist, rebuilt, sizeof(settings->banlist));
    return ESP_OK;
}

esp_err_t app_settings_set_username_banned(const char *username, bool banned)
{
    if (s_mutex == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    app_settings_t updated = s_settings;
    esp_err_t err = update_banlist(&updated, username, banned);
    if (err == ESP_OK) {
        err = write_locked(&updated);
    }
    if (err == ESP_OK) {
        s_settings = updated;
    }
    xSemaphoreGive(s_mutex);
    return err;
}
