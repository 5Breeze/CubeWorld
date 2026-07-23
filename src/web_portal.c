#include "web_portal.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_settings.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "network_manager.h"
#include "server_runtime.h"

#define POST_BODY_MAX 4096

static const char *TAG = "web_portal";
static httpd_handle_t s_server;

static const char *PAGE_HEAD =
    "<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>Bareiron 信标服务器</title><style>"
    "body{font-family:system-ui,sans-serif;background:#101418;color:#eef3f7;"
    "max-width:760px;margin:0 auto;padding:24px}"
    "main{background:#1b2229;border-radius:18px;padding:22px;box-shadow:0 8px 32px #0006}"
    "h1{font-size:1.45rem;margin-top:0}label{display:block;margin:14px 0 6px}"
    "input[type=text],input[type=password],input[type=number],textarea{width:100%;"
    "box-sizing:border-box;padding:11px;border-radius:9px;border:1px solid #46515b;"
    "background:#0f1418;color:#fff}textarea{min-height:130px;resize:vertical}"
    ".row{display:flex;gap:18px;flex-wrap:wrap;margin:12px 0}.row label{margin:0}"
    "button{margin-top:18px;background:#42b86a;color:#07120a;border:0;border-radius:10px;"
    "padding:12px 18px;font-weight:700;cursor:pointer}.hint{color:#aeb9c2;font-size:.9rem}"
    ".status{background:#11171c;border-radius:10px;padding:12px;margin-bottom:18px}"
    "</style></head><body><main>";

static void html_escape(const char *src, char *dst, size_t dst_size)
{
    size_t used = 0;
    if (dst_size == 0) {
        return;
    }
    while (*src != '\0' && used + 1 < dst_size) {
        const char *replacement = NULL;
        switch (*src) {
            case '&': replacement = "&amp;"; break;
            case '<': replacement = "&lt;"; break;
            case '>': replacement = "&gt;"; break;
            case '\"': replacement = "&quot;"; break;
            case '\'': replacement = "&#39;"; break;
            default: break;
        }
        if (replacement != NULL) {
            size_t length = strlen(replacement);
            if (used + length >= dst_size) {
                break;
            }
            memcpy(dst + used, replacement, length);
            used += length;
        } else {
            dst[used++] = *src;
        }
        ++src;
    }
    dst[used] = '\0';
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool form_value(const char *body, const char *key,
                       char *value, size_t value_size)
{
    const size_t key_len = strlen(key);
    const char *cursor = body;
    while (*cursor != '\0') {
        const char *entry_end = strchr(cursor, '&');
        if (entry_end == NULL) {
            entry_end = cursor + strlen(cursor);
        }
        const char *equal = memchr(cursor, '=', (size_t)(entry_end - cursor));
        if (equal != NULL && (size_t)(equal - cursor) == key_len &&
            memcmp(cursor, key, key_len) == 0) {
            if (value_size == 0) {
                return true;
            }
            const char *read = equal + 1;
            size_t used = 0;
            while (read < entry_end && used + 1 < value_size) {
                if (*read == '+') {
                    value[used++] = ' ';
                    ++read;
                } else if (*read == '%' && read + 2 < entry_end) {
                    int high = hex_value(read[1]);
                    int low = hex_value(read[2]);
                    if (high >= 0 && low >= 0) {
                        value[used++] = (char)((high << 4) | low);
                        read += 3;
                    } else {
                        value[used++] = *read++;
                    }
                } else {
                    value[used++] = *read++;
                }
            }
            value[used] = '\0';
            return true;
        }
        cursor = *entry_end == '&' ? entry_end + 1 : entry_end;
    }
    if (value_size > 0) {
        value[0] = '\0';
    }
    return false;
}

static esp_err_t root_handler(httpd_req_t *request)
{
    app_settings_t settings;
    app_settings_get(&settings);

    char escaped_ssid[APP_WIFI_SSID_MAX * 6 + 1];
    char ip[16];
    char *escaped_whitelist = calloc(1, APP_WHITELIST_TEXT_MAX * 6 + 1);
    char *form = calloc(1, APP_WHITELIST_TEXT_MAX * 6 + 3072);
    if (escaped_whitelist == NULL || form == NULL) {
        free(escaped_whitelist);
        free(form);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "out of memory");
    }

    html_escape(settings.wifi_ssid, escaped_ssid, sizeof(escaped_ssid));
    html_escape(settings.whitelist, escaped_whitelist,
                APP_WHITELIST_TEXT_MAX * 6 + 1);
    network_manager_get_ip_string(ip, sizeof(ip));

    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_send_chunk(request, PAGE_HEAD, HTTPD_RESP_USE_STRLEN);

    char header[512];
    snprintf(header, sizeof(header),
             "<h1>Bareiron ESP32-S3 信标服务器</h1>"
             "<div class='status'>服务器 IP：<b>%s</b><br>在线人数：<b>%u</b> / %u"
             "<br>AP 地址：<b>192.168.4.1</b></div>"
             "<form method='post' action='/save'>",
             ip, server_runtime_player_count(), settings.max_players);
    httpd_resp_send_chunk(request, header, HTTPD_RESP_USE_STRLEN);

    snprintf(form, APP_WHITELIST_TEXT_MAX * 6 + 3072,
             "<label>Wi-Fi 名称（SSID）</label>"
             "<input name='ssid' type='text' maxlength='32' value='%s'>"
             "<label>Wi-Fi 密码</label>"
             "<input name='password' type='password' maxlength='63' placeholder='留空则保留原密码'>"
             "<label><input type='checkbox' name='clear_password' value='1'> 清除已保存的 Wi-Fi 密码（开放热点）</label>"
             "<div class='row'>"
             "<label><input type='checkbox' name='lights' value='1' %s> 开启正常状态灯光</label>"
             "<label><input type='checkbox' name='buzzer' value='1' %s> 开启蜂鸣器</label>"
             "<label><input type='checkbox' name='whitelist_enabled' value='1' %s> 开启白名单</label>"
             "</div>"
             "<label>服务器最大人数 max（1-%d）</label>"
             "<input name='max_players' type='number' min='1' max='%d' value='%u'>"
             "<label>允许的 Minecraft 用户名 ID</label>"
             "<textarea name='whitelist' maxlength='%d' placeholder='每行一个，也可用逗号或空格分隔'>%s</textarea>"
             "<p class='hint'>AP 彩虹灯用于指示配置模式，不受正常灯光开关影响。保存任意配置后设备都会自动重启。用户名比较不区分大小写。</p>"
             "<button type='submit'>保存配置</button></form></main></body></html>",
             escaped_ssid,
             settings.lights_enabled ? "checked" : "",
             settings.buzzer_enabled ? "checked" : "",
             settings.whitelist_enabled ? "checked" : "",
             APP_MAX_PLAYERS_HARD, APP_MAX_PLAYERS_HARD, settings.max_players,
             APP_WHITELIST_TEXT_MAX, escaped_whitelist);
    esp_err_t err = httpd_resp_send_chunk(request, form, HTTPD_RESP_USE_STRLEN);
    free(escaped_whitelist);
    free(form);
    if (err != ESP_OK) {
        return err;
    }
    return httpd_resp_send_chunk(request, NULL, 0);
}

static void restart_task(void *argument)
{
    (void)argument;
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

static esp_err_t save_handler(httpd_req_t *request)
{
    if (request->content_len <= 0 || request->content_len > POST_BODY_MAX) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "invalid request size");
    }

    char *body = calloc(1, (size_t)request->content_len + 1U);
    if (body == NULL) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "out of memory");
    }
    int received = 0;
    while (received < request->content_len) {
        int result = httpd_req_recv(request, body + received,
                                    request->content_len - received);
        if (result == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (result <= 0) {
            free(body);
            return ESP_FAIL;
        }
        received += result;
    }

    app_settings_t previous;
    app_settings_t updated;
    app_settings_get(&previous);
    updated = previous;

    char value[APP_WHITELIST_TEXT_MAX + 1];
    if (form_value(body, "ssid", value, sizeof(value))) {
        strlcpy(updated.wifi_ssid, value, sizeof(updated.wifi_ssid));
    }
    const bool ssid_changed = strcmp(previous.wifi_ssid, updated.wifi_ssid) != 0;
    const bool clear_password = form_value(body, "clear_password", value,
                                            sizeof(value));
    if (clear_password) {
        updated.wifi_password[0] = '\0';
    } else if (form_value(body, "password", value, sizeof(value))) {
        if (value[0] != '\0') {
            strlcpy(updated.wifi_password, value, sizeof(updated.wifi_password));
        } else if (ssid_changed) {
            updated.wifi_password[0] = '\0';
        }
    }
    updated.lights_enabled = form_value(body, "lights", value, sizeof(value));
    updated.buzzer_enabled = form_value(body, "buzzer", value, sizeof(value));
    updated.whitelist_enabled = form_value(body, "whitelist_enabled", value,
                                           sizeof(value));
    if (form_value(body, "max_players", value, sizeof(value))) {
        long parsed = strtol(value, NULL, 10);
        if (parsed < 1) parsed = 1;
        if (parsed > APP_MAX_PLAYERS_HARD) parsed = APP_MAX_PLAYERS_HARD;
        updated.max_players = (uint8_t)parsed;
    }
    if (form_value(body, "whitelist", value, sizeof(value))) {
        strlcpy(updated.whitelist, value, sizeof(updated.whitelist));
    }
    free(body);

    esp_err_t err = app_settings_save(&updated);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "settings save failed: %s", esp_err_to_name(err));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "failed to save settings");
    }

    httpd_resp_set_type(request, "text/html; charset=utf-8");
    const char *response =
        "<html><meta charset='utf-8'><body><h2>保存成功，设备即将重启。</h2></body></html>";
    esp_err_t send_err = httpd_resp_send(request, response, HTTPD_RESP_USE_STRLEN);
    (void)xTaskCreate(restart_task, "config_restart", 2048, NULL, 2, NULL);
    return send_err;
}

esp_err_t web_portal_start(void)
{
    if (s_server != NULL) {
        return ESP_OK;
    }
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 6;
    config.stack_size = 6144;
    config.lru_purge_enable = true;

    esp_err_t err = httpd_start(&s_server, &config);
    if (err != ESP_OK) {
        return err;
    }

    const httpd_uri_t root_uri = {
        .uri = "/",
        .method = HTTP_GET,
        .handler = root_handler,
        .user_ctx = NULL,
    };
    const httpd_uri_t save_uri = {
        .uri = "/save",
        .method = HTTP_POST,
        .handler = save_handler,
        .user_ctx = NULL,
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(s_server, &root_uri));
    ESP_ERROR_CHECK(httpd_register_uri_handler(s_server, &save_uri));
    ESP_LOGI(TAG, "configuration portal started");
    return ESP_OK;
}
