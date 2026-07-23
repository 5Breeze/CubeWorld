#include "network_manager.h"

#include <stdio.h>
#include <string.h>

#include "app_settings.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lwip/ip4_addr.h"
#include "server_runtime.h"
#include "status_led.h"
#include "web_portal.h"

#define STA_CONNECT_TIMEOUT_US (20LL * 1000LL * 1000LL)
#define STA_MAX_RETRIES         5
#define AP_PASSWORD             "bareiron8"

static const char *TAG = "network";
static esp_netif_t *s_sta_netif;
static esp_netif_t *s_ap_netif;
static esp_timer_handle_t s_fallback_timer;
static SemaphoreHandle_t s_lock;
static bool s_wifi_started;
static bool s_ap_active;
static bool s_has_credentials;
static unsigned s_retry_count;
static char s_ip[16] = "0.0.0.0";
static char s_ap_ssid[33] = "Bareiron";

static esp_err_t configure_ap(void)
{
    uint8_t mac[6] = {0};
    esp_err_t err = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    if (err != ESP_OK) {
        return err;
    }

    wifi_config_t ap_cfg = {0};
    snprintf(s_ap_ssid, sizeof(s_ap_ssid),
             "Bareiron-%02X%02X", mac[4], mac[5]);
    strlcpy((char *)ap_cfg.ap.ssid, s_ap_ssid, sizeof(ap_cfg.ap.ssid));
    strlcpy((char *)ap_cfg.ap.password, AP_PASSWORD,
            sizeof(ap_cfg.ap.password));
    ap_cfg.ap.ssid_len = 0;
    ap_cfg.ap.channel = 1;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap_cfg.ap.pmf_cfg.required = false;
    return esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
}

void network_manager_request_ap(void)
{
    if (s_lock == NULL || !s_wifi_started) {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_ap_active) {
        xSemaphoreGive(s_lock);
        return;
    }

    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) {
        err = configure_ap();
    }
    if (err == ESP_OK) {
        s_ap_active = true;
        status_led_set_ap_mode(true);
        err = web_portal_start();
    }

    if (err == ESP_OK) {
        ESP_LOGW(TAG, "AP mode active: SSID %s, password %s",
                 s_ap_ssid, AP_PASSWORD);
        ESP_LOGW(TAG, "configuration page: http://192.168.4.1/");
    } else {
        ESP_LOGE(TAG, "failed to enter AP mode: %s", esp_err_to_name(err));
        if (s_has_credentials) {
            (void)esp_wifi_set_mode(WIFI_MODE_STA);
        }
        s_ap_active = false;
        status_led_set_ap_mode(false);
    }
    xSemaphoreGive(s_lock);
}

static void fallback_timer_callback(void *argument)
{
    (void)argument;
    ESP_LOGW(TAG, "STA connection timed out; enabling AP portal");
    network_manager_request_ap();
}

static void start_fallback_timer(void)
{
    if (s_fallback_timer == NULL) {
        return;
    }
    (void)esp_timer_stop(s_fallback_timer);
    (void)esp_timer_start_once(s_fallback_timer, STA_CONNECT_TIMEOUT_US);
}

static void event_handler(void *argument, esp_event_base_t event_base,
                          int32_t event_id, void *event_data)
{
    (void)argument;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        if (s_has_credentials) {
            ESP_LOGI(TAG, "connecting to configured Wi-Fi");
            (void)esp_wifi_connect();
            start_fallback_timer();
        }
        return;
    }

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        strcpy(s_ip, "0.0.0.0");
        if (!s_has_credentials) {
            network_manager_request_ap();
            return;
        }
        if (s_retry_count < STA_MAX_RETRIES) {
            ++s_retry_count;
            ESP_LOGW(TAG, "Wi-Fi disconnected; retry %u/%u",
                     s_retry_count, STA_MAX_RETRIES);
            (void)esp_wifi_connect();
        } else {
            ESP_LOGW(TAG, "Wi-Fi unavailable; enabling AP portal");
            network_manager_request_ap();
        }
        return;
    }

    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *got_ip = (const ip_event_got_ip_t *)event_data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&got_ip->ip_info.ip));
        s_retry_count = 0;
        if (s_fallback_timer != NULL) {
            (void)esp_timer_stop(s_fallback_timer);
        }
        ESP_LOGI(TAG, "station IP: %s", s_ip);
        if (!s_ap_active) {
            status_led_set_ap_mode(false);
        }
        (void)server_runtime_start();
    }
}

esp_err_t network_manager_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    app_settings_t settings;
    app_settings_get(&settings);
    s_has_credentials = settings.wifi_ssid[0] != '\0';

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();
    if (s_sta_netif == NULL || s_ap_netif == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const wifi_init_config_t wifi_init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&wifi_init_cfg);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                     event_handler, NULL);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                     event_handler, NULL);
    if (err != ESP_OK) {
        return err;
    }

    const esp_timer_create_args_t timer_args = {
        .callback = fallback_timer_callback,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "wifi_fallback",
        .skip_unhandled_events = true,
    };
    err = esp_timer_create(&timer_args, &s_fallback_timer);
    if (err != ESP_OK) {
        return err;
    }

    /* Enable the requested interface before applying its configuration.
     * esp_wifi_set_config() returns ESP_ERR_WIFI_MODE when WIFI_IF_STA/AP is
     * not enabled in the current Wi-Fi mode.  This matters on the saved-
     * credentials path because the driver is still in WIFI_MODE_NULL just
     * after esp_wifi_init(). */
    err = esp_wifi_set_mode(s_has_credentials ? WIFI_MODE_STA
                                              : WIFI_MODE_APSTA);
    if (err != ESP_OK) {
        return err;
    }

    wifi_config_t sta_cfg = {0};
    if (s_has_credentials) {
        const size_t ssid_len = strnlen(settings.wifi_ssid,
                                         APP_WIFI_SSID_MAX);
        memcpy(sta_cfg.sta.ssid, settings.wifi_ssid, ssid_len);
        strlcpy((char *)sta_cfg.sta.password, settings.wifi_password,
                sizeof(sta_cfg.sta.password));
        sta_cfg.sta.threshold.authmode = settings.wifi_password[0] == '\0'
                                            ? WIFI_AUTH_OPEN
                                            : WIFI_AUTH_WPA2_PSK;
        sta_cfg.sta.pmf_cfg.capable = true;
        sta_cfg.sta.pmf_cfg.required = false;
        err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
        if (err != ESP_OK) {
            return err;
        }
    } else {
        err = configure_ap();
        if (err != ESP_OK) {
            return err;
        }
    }
    err = esp_wifi_set_ps(WIFI_PS_NONE);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_start();
    if (err != ESP_OK) {
        return err;
    }
    s_wifi_started = true;

    if (!s_has_credentials) {
        s_ap_active = true;
        status_led_set_ap_mode(true);
        err = web_portal_start();
        if (err != ESP_OK) {
            return err;
        }
        ESP_LOGW(TAG, "no Wi-Fi credentials; AP portal started");
        ESP_LOGW(TAG, "SSID %s, password %s, http://192.168.4.1/",
                 s_ap_ssid, AP_PASSWORD);
    }
    return ESP_OK;
}

bool network_manager_ap_active(void)
{
    return s_ap_active;
}

void network_manager_get_ip_string(char *buffer, size_t buffer_size)
{
    if (buffer == NULL || buffer_size == 0) {
        return;
    }
    strlcpy(buffer, s_ip, buffer_size);
}
