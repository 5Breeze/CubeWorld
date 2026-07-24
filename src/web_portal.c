#include "web_portal.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_settings.h"
#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "network_manager.h"
#include "server_runtime.h"
#include "world_admin.h"

#define POST_BODY_MAX 4096
#define PORTAL_SCRATCH_SIZE (APP_WHITELIST_TEXT_MAX * 6U + 3072U)
#define PORTAL_HTTP_STACK_SIZE 16384

#define SEND_OR_RETURN(expression) do { \
    const esp_err_t send_result__ = (expression); \
    if (send_result__ != ESP_OK) return send_result__; \
} while (0)

static const char *TAG = "web_portal";
static httpd_handle_t s_server;

static void *portal_calloc(size_t count, size_t size)
{
    if (count != 0U && size > SIZE_MAX / count) {
        return NULL;
    }
    const size_t total = count * size;
    void *memory = heap_caps_calloc(1, total,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (memory == NULL) {
        memory = calloc(1, total);
    }
    return memory;
}

static const char *PAGE_HEAD =
    "<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>Bareiron 管理中心</title><style>"
    ":root{color-scheme:dark}*{box-sizing:border-box}"
    "body{font-family:system-ui,-apple-system,sans-serif;background:#0d1216;color:#eef3f7;"
    "max-width:920px;margin:0 auto;padding:20px}"
    "main{background:#182027;border-radius:18px;padding:22px;box-shadow:0 8px 32px #0007}"
    "h1{font-size:1.55rem;margin:0 0 16px}h2{font-size:1.15rem;margin:28px 0 12px}"
    "label{display:block;margin:14px 0 6px}"
    "input[type=text],input[type=password],input[type=number],textarea,input[type=file]{width:100%;"
    "padding:11px;border-radius:9px;border:1px solid #46515b;background:#0f1418;color:#fff}"
    "textarea{min-height:130px;resize:vertical}.row{display:flex;gap:16px;flex-wrap:wrap;margin:12px 0}"
    ".row>*{flex:1 1 220px}.row label{margin:0}.card{background:#10171c;border:1px solid #2b3740;"
    "border-radius:12px;padding:15px}.status{background:#10171c;border-radius:12px;padding:14px;line-height:1.7}"
    ".metric{display:flex;justify-content:space-between;gap:14px}.bar{height:10px;background:#2a343c;"
    "border-radius:999px;overflow:hidden;margin:7px 0 12px}.bar>i{display:block;height:100%;background:#42b86a}"
    "button,.button{display:inline-block;margin-top:12px;background:#42b86a;color:#07120a;border:0;"
    "border-radius:10px;padding:11px 16px;font-weight:750;cursor:pointer;text-decoration:none}"
    ".secondary{background:#4a8fc7;color:#06121c}.danger{background:#df5b5b;color:#210606}"
    ".hint{color:#aeb9c2;font-size:.9rem;line-height:1.5}.warn{color:#ffcb75}"
    "table{width:100%;border-collapse:collapse;font-size:.92rem}th,td{text-align:left;padding:9px 7px;"
    "border-bottom:1px solid #303b44}code{word-break:break-all}.actions{display:flex;gap:10px;flex-wrap:wrap}"
    "</style></head><body><main>";

static const char *PAGE_SCRIPT =
    "<script>"
    "async function uploadData(kind,inputId){"
    "const f=document.getElementById(inputId).files[0];"
    "if(!f){alert('请先选择导出得到的 .bin 文件');return;}"
    "if(!confirm('导入会在重启后替换对应数据，继续吗？'))return;"
    "const b=document.getElementById('upload-'+kind);b.disabled=true;b.textContent='上传中…';"
    "try{const r=await fetch('/import/'+kind,{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:f});"
    "const t=await r.text();document.open();document.write(t);document.close();}"
    "catch(e){alert('上传失败：'+e);b.disabled=false;b.textContent='导入并重启';}}"
    "function confirmClear(){return confirm('确定清除世界方块修改吗？玩家资料会保留，设备随后重启。');}"
    "</script>";

static void html_escape(const char *src, char *dst, size_t dst_size)
{
    size_t used = 0;
    if (dst_size == 0) return;
    while (*src != '\0' && used + 1 < dst_size) {
        const char *replacement = NULL;
        switch (*src) {
            case '&': replacement = "&amp;"; break;
            case '<': replacement = "&lt;"; break;
            case '>': replacement = "&gt;"; break;
            case '"': replacement = "&quot;"; break;
            case '\'': replacement = "&#39;"; break;
            default: break;
        }
        if (replacement != NULL) {
            const size_t length = strlen(replacement);
            if (used + length >= dst_size) break;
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
        if (entry_end == NULL) entry_end = cursor + strlen(cursor);
        const char *equal = memchr(cursor, '=', (size_t)(entry_end - cursor));
        if (equal != NULL && (size_t)(equal - cursor) == key_len &&
            memcmp(cursor, key, key_len) == 0) {
            if (value_size == 0) return true;
            const char *read = equal + 1;
            size_t used = 0;
            while (read < entry_end && used + 1 < value_size) {
                if (*read == '+') {
                    value[used++] = ' ';
                    ++read;
                } else if (*read == '%' && read + 2 < entry_end) {
                    const int high = hex_value(read[1]);
                    const int low = hex_value(read[2]);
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
    if (value_size > 0) value[0] = '\0';
    return false;
}

static void format_bytes(uint64_t bytes, char *buffer, size_t buffer_size)
{
    if (bytes >= 1024ULL * 1024ULL) {
        snprintf(buffer, buffer_size, "%.2f MiB",
                 (double)bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        snprintf(buffer, buffer_size, "%.2f KiB", (double)bytes / 1024.0);
    } else {
        snprintf(buffer, buffer_size, "%" PRIu64 " B", bytes);
    }
}

static esp_err_t send_chunk(httpd_req_t *request, const char *text)
{
    return httpd_resp_send_chunk(request, text, HTTPD_RESP_USE_STRLEN);
}

static bool require_ap(httpd_req_t *request)
{
    if (network_manager_ap_active()) {
        return true;
    }
    (void)httpd_resp_send_err(request, HTTPD_403_FORBIDDEN,
                              "management is available only in AP mode");
    return false;
}

static esp_err_t root_handler(httpd_req_t *request)
{
    esp_err_t result = ESP_OK;
    app_settings_t *settings = portal_calloc(1, sizeof(*settings));
    world_admin_status_t *storage = portal_calloc(1, sizeof(*storage));
    char *escaped_whitelist = portal_calloc(
        1, APP_WHITELIST_TEXT_MAX * 6U + 1U);
    char *scratch = portal_calloc(1, PORTAL_SCRATCH_SIZE);

    if (settings == NULL || storage == NULL ||
        escaped_whitelist == NULL || scratch == NULL) {
        result = httpd_resp_send_err(request,
                                     HTTPD_500_INTERNAL_SERVER_ERROR,
                                     "out of memory");
        goto cleanup;
    }

    app_settings_get(settings);
    const esp_err_t status_err = world_admin_get_status(storage);

    char escaped_ssid[APP_WIFI_SSID_MAX * 6 + 1];
    char ip[16];
    html_escape(settings->wifi_ssid, escaped_ssid, sizeof(escaped_ssid));
    html_escape(settings->whitelist, escaped_whitelist,
                APP_WHITELIST_TEXT_MAX * 6U + 1U);
    network_manager_get_ip_string(ip, sizeof(ip));

    const double world_percent = storage->total_block_slots == 0U
        ? 0.0
        : (double)storage->used_block_slots * 100.0 /
          (double)storage->total_block_slots;
    const uint64_t volume_used =
        storage->volume_total_bytes >= storage->volume_free_bytes
            ? storage->volume_total_bytes - storage->volume_free_bytes
            : 0U;
    const double volume_percent = storage->volume_total_bytes == 0U
        ? 0.0
        : (double)volume_used * 100.0 /
          (double)storage->volume_total_bytes;

    char total_text[32];
    char used_text[32];
    char world_file_text[32];
    format_bytes(storage->volume_total_bytes, total_text, sizeof(total_text));
    format_bytes(volume_used, used_text, sizeof(used_text));
    format_bytes(storage->world_file_bytes, world_file_text,
                 sizeof(world_file_text));

    httpd_resp_set_type(request, "text/html; charset=utf-8");
    result = send_chunk(request, PAGE_HEAD);
    if (result != ESP_OK) goto cleanup;

    snprintf(scratch, PORTAL_SCRATCH_SIZE,
             "<h1>Bareiron ESP32-S3 管理中心</h1>"
             "<div class='status'>服务器 IP：<b>%s</b><br>在线人数：<b>%u</b> / %u"
             "<br>AP 地址：<b>192.168.4.1</b><br>存储状态：<b>%s</b></div>"
             "<h2>世界与 NAND 占用</h2><div class='row'>"
             "<div class='card'><div class='metric'><b>世界修改槽</b><span>%.2f%%</span></div>"
             "<div class='bar'><i style='width:%.2f%%'></i></div>"
             "<div class='hint'>%" PRIu32 " / %" PRIu32 " 个 BlockChange 槽已使用；world.bin：%s</div></div>"
             "<div class='card'><div class='metric'><b>NAND 文件系统</b><span>%.2f%%</span></div>"
             "<div class='bar'><i style='width:%.2f%%'></i></div>"
             "<div class='hint'>已用 %s / 总计 %s</div></div></div>",
             ip, server_runtime_player_count(), settings->max_players,
             status_err == ESP_OK && storage->volume_ready
                 ? (storage->world_file_present
                        ? (storage->world_file_valid
                               ? "正常"
                               : "world.bin 长度异常")
                        : "尚未创建 world.bin")
                 : "不可用",
             world_percent, world_percent, storage->used_block_slots,
             storage->total_block_slots, world_file_text,
             volume_percent, volume_percent, used_text, total_text);
    result = send_chunk(request, scratch);
    if (result != ESP_OK) goto cleanup;

    result = send_chunk(request,
        "<h2>已保存玩家</h2><div class='card'>");
    if (result != ESP_OK) goto cleanup;

    if (!storage->world_file_valid || storage->saved_player_count == 0U) {
        result = send_chunk(request,
            "<p class='hint'>当前 world.bin 中没有可识别的玩家资料。</p>");
        if (result != ESP_OK) goto cleanup;
    } else {
        result = send_chunk(request,
            "<table><thead><tr><th>玩家</th><th>UUID</th><th>位置</th>"
            "<th>生命/饥饿</th></tr></thead><tbody>");
        if (result != ESP_OK) goto cleanup;

        for (uint8_t index = 0;
             index < storage->saved_player_count; ++index) {
            char escaped_name[(WORLD_ADMIN_PLAYER_NAME_MAX + 1) * 6];
            html_escape(storage->players[index].name, escaped_name,
                        sizeof(escaped_name));
            snprintf(scratch, PORTAL_SCRATCH_SIZE,
                     "<tr><td><b>%s</b></td><td><code>%s</code></td>"
                     "<td>%d, %u, %d</td><td>%u / %u</td></tr>",
                     escaped_name, storage->players[index].uuid,
                     storage->players[index].x,
                     storage->players[index].y,
                     storage->players[index].z,
                     storage->players[index].health,
                     storage->players[index].hunger);
            result = send_chunk(request, scratch);
            if (result != ESP_OK) goto cleanup;
        }
        result = send_chunk(request, "</tbody></table>");
        if (result != ESP_OK) goto cleanup;
    }

    result = send_chunk(request, "</div>");
    if (result != ESP_OK) goto cleanup;

    snprintf(scratch, PORTAL_SCRATCH_SIZE,
        "<h2>备份、恢复与清除</h2><div class='row'>"
        "<div class='card'><b>世界数据</b><p class='hint'>包含 %zu 字节的方块修改区，不包含玩家资料。</p>"
        "<div class='actions'><a class='button secondary' href='/export/world'>导出世界</a></div>"
        "<label>导入世界备份</label><input id='world-file' type='file' accept='.bin,application/octet-stream'>"
        "<button id='upload-world' type='button' onclick=\"uploadData('world','world-file')\">导入并重启</button></div>"
        "<div class='card'><b>玩家数据</b><p class='hint'>包含 %zu 字节的 16 个玩家槽；导入时会清除连接句柄等瞬时状态。</p>"
        "<div class='actions'><a class='button secondary' href='/export/players'>导出玩家</a></div>"
        "<label>导入玩家备份</label><input id='players-file' type='file' accept='.bin,application/octet-stream'>"
        "<button id='upload-players' type='button' onclick=\"uploadData('players','players-file')\">导入并重启</button></div>"
        "</div><div class='card'><b>一键清除世界</b>"
        "<p class='hint'>清空所有方块修改槽，恢复程序种子生成的基础世界；已保存玩家、背包和位置会保留。操作在重启早期原子替换 world.bin，并保留上一份 world.bin.bak。</p>"
        "<form method='post' action='/world/clear' onsubmit='return confirmClear()'>"
        "<button class='danger' type='submit'>清除世界并重启</button></form></div>"
        "<p class='hint warn'>导出的数据是最近一次已写入 world.bin 的快照，最多可能比内存状态落后约 15 秒。导入文件带版本、结构尺寸和 CRC32 校验，只接受本工程导出的兼容文件。</p>",
        world_admin_world_payload_size(),
        world_admin_players_payload_size());
    result = send_chunk(request, scratch);
    if (result != ESP_OK) goto cleanup;

    result = send_chunk(request,
        "<h2>服务器配置</h2><form method='post' action='/save'>");
    if (result != ESP_OK) goto cleanup;

    snprintf(scratch, PORTAL_SCRATCH_SIZE,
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
             "<p class='hint'>LIS2DW12 单次双击会在 1 秒判定窗口结束后同时切换灯光和蜂鸣器；1 秒内连续两次双击会重启进入 AP。AP 彩虹灯用于指示配置模式，不受正常灯光开关影响。保存配置后设备自动重启并恢复正常 STA 启动。用户名比较不区分大小写。</p>"
             "<button type='submit'>保存配置</button></form>",
             escaped_ssid,
             settings->lights_enabled ? "checked" : "",
             settings->buzzer_enabled ? "checked" : "",
             settings->whitelist_enabled ? "checked" : "",
             APP_MAX_PLAYERS_HARD, APP_MAX_PLAYERS_HARD,
             settings->max_players, APP_WHITELIST_TEXT_MAX,
             escaped_whitelist);
    result = send_chunk(request, scratch);
    if (result != ESP_OK) goto cleanup;

    result = send_chunk(request, PAGE_SCRIPT);
    if (result != ESP_OK) goto cleanup;
    result = send_chunk(request, "</main></body></html>");
    if (result != ESP_OK) goto cleanup;
    result = httpd_resp_send_chunk(request, NULL, 0);

cleanup:
    free(settings);
    free(storage);
    free(escaped_whitelist);
    free(scratch);
    return result;
}

static void restart_task(void *argument)
{
    (void)argument;
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

static esp_err_t send_restart_page(httpd_req_t *request, const char *message)
{
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    char response[520];
    snprintf(response, sizeof(response),
             "<!doctype html><meta charset='utf-8'><meta name='viewport' content='width=device-width'>"
             "<body style='font-family:system-ui;background:#101418;color:#eef3f7;padding:30px'>"
             "<h2>%s</h2><p>设备将在约 1.5 秒后重启。存在有效 Wi-Fi 配置时将恢复 STA/服务器模式；没有 Wi-Fi 配置时会重新进入 AP。</p></body>",
             message);
    const esp_err_t err = httpd_resp_send(request, response,
                                           HTTPD_RESP_USE_STRLEN);
    (void)xTaskCreate(restart_task, "admin_restart", 2048, NULL, 2, NULL);
    return err;
}

static esp_err_t save_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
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
        const int result = httpd_req_recv(request, body + received,
                                          request->content_len - received);
        if (result == HTTPD_SOCK_ERR_TIMEOUT) continue;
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

    const esp_err_t err = app_settings_save(&updated);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "settings save failed: %s", esp_err_to_name(err));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "failed to save settings");
    }
    return send_restart_page(request, "保存成功");
}

static esp_err_t export_world_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
    return world_admin_send_export(request, WORLD_ADMIN_DATASET_WORLD);
}

static esp_err_t export_players_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
    return world_admin_send_export(request, WORLD_ADMIN_DATASET_PLAYERS);
}

static esp_err_t import_world_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
    const esp_err_t err = world_admin_receive_import(
        request, WORLD_ADMIN_DATASET_WORLD);
    if (err != ESP_OK) return err;
    return send_restart_page(request, "世界导入文件校验成功");
}

static esp_err_t import_players_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
    const esp_err_t err = world_admin_receive_import(
        request, WORLD_ADMIN_DATASET_PLAYERS);
    if (err != ESP_OK) return err;
    return send_restart_page(request, "玩家导入文件校验成功");
}

static esp_err_t clear_world_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
    const esp_err_t err = world_admin_schedule_clear_world();
    if (err != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "cannot schedule world clear");
    }
    return send_restart_page(request, "世界清除任务已安排，玩家资料将保留");
}

esp_err_t web_portal_start(void)
{
    if (s_server != NULL) return ESP_OK;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 16;
    config.stack_size = PORTAL_HTTP_STACK_SIZE;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 20;
    config.send_wait_timeout = 20;

    esp_err_t err = httpd_start(&s_server, &config);
    if (err != ESP_OK) return err;

    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = root_handler},
        {.uri = "/save", .method = HTTP_POST, .handler = save_handler},
        {.uri = "/export/world", .method = HTTP_GET,
         .handler = export_world_handler},
        {.uri = "/export/players", .method = HTTP_GET,
         .handler = export_players_handler},
        {.uri = "/import/world", .method = HTTP_POST,
         .handler = import_world_handler},
        {.uri = "/import/players", .method = HTTP_POST,
         .handler = import_players_handler},
        {.uri = "/world/clear", .method = HTTP_POST,
         .handler = clear_world_handler},
        /* Common captive-portal probes: return the management page. */
        {.uri = "/generate_204", .method = HTTP_GET,
         .handler = root_handler},
        {.uri = "/gen_204", .method = HTTP_GET,
         .handler = root_handler},
        {.uri = "/hotspot-detect.html", .method = HTTP_GET,
         .handler = root_handler},
        {.uri = "/ncsi.txt", .method = HTTP_GET,
         .handler = root_handler},
        {.uri = "/connecttest.txt", .method = HTTP_GET,
         .handler = root_handler},
        {.uri = "/redirect", .method = HTTP_GET,
         .handler = root_handler},
    };
    for (size_t index = 0; index < sizeof(routes) / sizeof(routes[0]); ++index) {
        err = httpd_register_uri_handler(s_server, &routes[index]);
        if (err != ESP_OK) {
            httpd_stop(s_server);
            s_server = NULL;
            return err;
        }
    }
    ESP_LOGI(TAG, "configuration and world management portal started");
    return ESP_OK;
}
