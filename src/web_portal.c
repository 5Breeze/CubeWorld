#include "web_portal.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_settings.h"
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "network_manager.h"
#include "portal_bg.h"
#include "world_admin.h"

#define POST_BODY_MAX 12288
#define PORTAL_SCRATCH_SIZE 8192
#define PORTAL_HTTP_STACK_SIZE 20480

static const char *TAG = "web_portal";
static httpd_handle_t s_server;

static void *portal_calloc(size_t count, size_t size)
{
    if (count != 0U && size > SIZE_MAX / count) return NULL;
    const size_t total = count * size;
    void *memory = heap_caps_calloc(1, total,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return memory != NULL ? memory : calloc(1, total);
}

static const char *PAGE_HEAD =
"<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>Bareiron Control Center</title><style>"
":root{color-scheme:dark;--ink:#f4fff9;--accent:#5cf29a;--glass:rgba(244,255,249,.10);--line:rgba(244,255,249,.22);--soft:rgba(244,255,249,.72)}"
"*{box-sizing:border-box}html{scroll-behavior:smooth}body{margin:0;color:var(--ink);font-family:system-ui,-apple-system,'Segoe UI',sans-serif;min-height:100vh;background:#07110d}"
"body:before{content:'';position:fixed;inset:0;z-index:-2;background-image:linear-gradient(110deg,rgba(0,0,0,.78),rgba(0,0,0,.36)),url('/assets/bg.webp');background-size:cover;background-position:center}"
"body:after{content:'';position:fixed;inset:0;z-index:-1;background:radial-gradient(circle at 70% 12%,rgba(92,242,154,.16),transparent 34%)}"
"a{color:inherit}.shell{display:grid;grid-template-columns:260px minmax(0,1fr);gap:18px;max-width:1480px;margin:auto;padding:18px}"
".glass{background:var(--glass);border:1px solid var(--line);box-shadow:0 20px 70px rgba(0,0,0,.32);backdrop-filter:blur(22px) saturate(125%);-webkit-backdrop-filter:blur(22px) saturate(125%)}"
"aside{position:sticky;top:18px;height:calc(100vh - 36px);border-radius:24px;padding:20px;display:flex;flex-direction:column;overflow:auto}"
".brand{font-size:1.25rem;font-weight:900;letter-spacing:.02em}.brand small{display:block;color:var(--soft);font-size:.72rem;font-weight:600;margin-top:5px}"
".nav{display:grid;gap:7px;margin:24px 0}.nav a{padding:11px 13px;border-radius:12px;text-decoration:none;color:var(--soft);border:1px solid transparent}"
".nav a:hover,.nav a.active{color:var(--ink);border-color:var(--line);background:rgba(92,242,154,.13)}.aside-foot{margin-top:auto;display:grid;gap:10px}"
".content{min-width:0;display:grid;gap:18px}.panel{border-radius:24px;padding:24px;scroll-margin-top:18px}.hero{padding:30px}"
".eyebrow{color:var(--accent);font-size:.76rem;text-transform:uppercase;letter-spacing:.16em;font-weight:850}.hero h1{font-size:clamp(1.8rem,4vw,3.4rem);margin:.35rem 0 .7rem;line-height:1.02}.hero p{color:var(--soft);max-width:760px;line-height:1.65}"
".grid{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:14px}.card{background:rgba(244,255,249,.075);border:1px solid var(--line);border-radius:18px;padding:17px}"
".metric-label{font-size:.78rem;color:var(--soft)}.metric-value{font-size:1.35rem;font-weight:850;margin-top:5px}.section-title{display:flex;align-items:flex-start;justify-content:space-between;gap:15px;margin-bottom:16px}.section-title h2{margin:0;font-size:1.28rem}.section-title p{margin:.35rem 0 0;color:var(--soft);font-size:.9rem;line-height:1.5}"
".row{display:flex;gap:14px;flex-wrap:wrap}.row>*{flex:1 1 230px}label{display:block;font-size:.86rem;font-weight:720;margin:13px 0 7px}"
"input,textarea,select{width:100%;border:1px solid var(--line);background:rgba(244,255,249,.08);color:var(--ink);border-radius:12px;padding:11px 12px;outline:none}"
"input:focus,textarea:focus,select:focus{border-color:var(--accent);box-shadow:0 0 0 3px rgba(92,242,154,.14)}input[type=checkbox]{width:auto;accent-color:var(--accent)}input[type=color]{padding:3px;height:38px;min-width:56px}textarea{min-height:120px;resize:vertical}"
"button,.button{border:1px solid var(--accent);background:var(--accent);color:#062014;border-radius:12px;padding:10px 14px;font-weight:850;cursor:pointer;text-decoration:none;display:inline-flex;align-items:center;justify-content:center;gap:7px}"
".ghost{background:rgba(244,255,249,.07);color:var(--ink);border-color:var(--line)}.danger{background:transparent;color:var(--accent);border-color:var(--accent)}button:disabled{opacity:.45;cursor:not-allowed}"
".actions{display:flex;gap:9px;flex-wrap:wrap}.hint{font-size:.85rem;color:var(--soft);line-height:1.6}.pill{display:inline-flex;align-items:center;border:1px solid var(--line);border-radius:999px;padding:4px 9px;font-size:.72rem}.pill.on{border-color:var(--accent);color:var(--accent)}"
".table-wrap{overflow:auto;border:1px solid var(--line);border-radius:16px}table{border-collapse:collapse;width:100%;min-width:760px;font-size:.86rem}th,td{padding:11px 10px;border-bottom:1px solid rgba(244,255,249,.13);text-align:left;vertical-align:middle}th{color:var(--soft);font-size:.74rem;text-transform:uppercase;letter-spacing:.06em}tr:last-child td{border-bottom:0}"
".bar{height:9px;background:rgba(244,255,249,.13);border-radius:999px;overflow:hidden;margin:9px 0}.bar i{display:block;height:100%;background:var(--accent);border-radius:inherit}"
".profile-table{min-width:1050px}.profile-table td{white-space:nowrap}.profile-table input[type=number]{width:92px}.profile-table .preview{width:110px;height:30px;border-radius:999px;border:1px solid var(--line)}"
".split{display:grid;grid-template-columns:1fr 1fr;gap:14px}.notice{border-left:3px solid var(--accent);padding:10px 13px;background:rgba(92,242,154,.09);border-radius:0 12px 12px 0}.lang{width:100%}"
"@media(max-width:900px){.shell{grid-template-columns:1fr;padding:10px}aside{position:relative;top:0;height:auto;padding:14px;border-radius:18px}.nav{display:flex;overflow:auto;margin:14px 0}.nav a{white-space:nowrap}.aside-foot{grid-template-columns:1fr 1fr}.grid,.split{grid-template-columns:1fr}.panel{padding:18px;border-radius:18px}}"
"</style></head><body><div class='shell'><aside class='glass'><div class='brand'>BAREIRON<small>ESP32-S3 · W25N01GV · v14</small></div><nav class='nav'>"
"<a href='#overview' data-zh='概览' data-en='Overview'>概览</a><a href='#players' data-zh='玩家管理' data-en='Players'>玩家管理</a><a href='#lighting' data-zh='灯光曲线' data-en='Lighting'>灯光曲线</a><a href='#access' data-zh='网络与访问' data-en='Network & Access'>网络与访问</a><a href='#world' data-zh='世界与存储' data-en='World & Storage'>世界与存储</a><a href='#backup' data-zh='备份与恢复' data-en='Backup & Restore'>备份与恢复</a><a href='#system' data-zh='系统' data-en='System'>系统</a>"
"</nav><div class='aside-foot'><button class='ghost lang' onclick='toggleLang()' id='langButton'>EN</button><a class='button ghost' href='/' data-zh='刷新状态' data-en='Refresh'>刷新状态</a></div></aside><main class='content'>";

static const char *PAGE_SCRIPT =
"<script>const L={zh:{pick:'请先选择导出的 .bin 文件',importConfirm:'导入会替换对应数据并重启，继续吗？',uploading:'上传中…',uploadFail:'上传失败：',clear:'确定清除全部世界方块修改吗？玩家资料会保留。',none:'请先选择至少一名玩家',del:'确定删除所选玩家存档吗？',delall:'确定删除全部已保存玩家吗？',ban:'确定封禁所选玩家吗？',unban:'确定解除所选玩家封禁吗？',bandel:'确定封禁并删除所选玩家存档吗？'},en:{pick:'Choose a previously exported .bin file first.',importConfirm:'Import replaces the selected dataset and reboots. Continue?',uploading:'Uploading…',uploadFail:'Upload failed: ',clear:'Clear all block changes? Saved player data is kept.',none:'Select at least one player.',del:'Delete selected player saves?',delall:'Delete every saved player?',ban:'Ban selected players?',unban:'Unban selected players?',bandel:'Ban and delete selected player saves?'}};"
"let lang=localStorage.getItem('bareiron-lang')||'zh';function tr(k){return L[lang][k]||k}function setLang(v){lang=v;localStorage.setItem('bareiron-lang',v);document.documentElement.lang=v==='zh'?'zh-CN':'en';document.querySelectorAll('[data-zh]').forEach(e=>e.textContent=e.dataset[v]);document.querySelectorAll('[data-ph-zh]').forEach(e=>e.placeholder=e.dataset[v==='zh'?'phZh':'phEn']);document.getElementById('langButton').textContent=v==='zh'?'EN':'中文'}function toggleLang(){setLang(lang==='zh'?'en':'zh')}"
"function selectedMask(){let m=0;document.querySelectorAll('.player-select:checked').forEach(e=>m|=(1<<Number(e.dataset.slot)));return m}async function playerAction(action,mask){mask=mask===undefined?selectedMask():mask;if(!mask){alert(tr('none'));return}const key=action==='delete'?'del':action==='delete_all'?'delall':action==='ban'?'ban':action==='unban'?'unban':'bandel';if(!confirm(tr(key)))return;const r=await fetch('/players/action',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({action,mask:String(mask)})});if(!r.ok){alert(await r.text());return}location.href='/#players';location.reload()}"
"async function uploadData(kind,inputId){const f=document.getElementById(inputId).files[0];if(!f){alert(tr('pick'));return}if(!confirm(tr('importConfirm')))return;const b=document.getElementById('upload-'+kind);b.disabled=true;b.textContent=tr('uploading');try{const r=await fetch('/import/'+kind,{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:f});const t=await r.text();document.open();document.write(t);document.close()}catch(e){alert(tr('uploadFail')+e);b.disabled=false}}function confirmClear(){return confirm(tr('clear'))}"
"function syncProfile(i){const on=document.getElementById('def-'+i).checked;document.querySelectorAll('[data-profile=\"'+i+'\"]').forEach(e=>e.disabled=!on);const a=document.getElementById('a-'+i).value,b=document.getElementById('b-'+i).value;document.getElementById('preview-'+i).style.background='linear-gradient(90deg,'+a+','+b+')'}document.addEventListener('DOMContentLoaded',()=>{setLang(lang);for(let i=0;i<=16;i++)syncProfile(i);const links=[...document.querySelectorAll('.nav a')];const obs=new IntersectionObserver(es=>es.forEach(e=>{if(e.isIntersecting){links.forEach(a=>a.classList.toggle('active',a.hash==='#'+e.target.id))}}),{rootMargin:'-20% 0px -70% 0px'});document.querySelectorAll('main section').forEach(s=>obs.observe(s))});</script>";

static void html_escape(const char *src, char *dst, size_t dst_size)
{
    size_t used = 0;
    if (dst_size == 0U) return;
    while (*src != '\0' && used + 1U < dst_size) {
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

static bool form_value(const char *body, const char *key, char *value, size_t value_size)
{
    const size_t key_len = strlen(key);
    const char *cursor = body;
    while (*cursor != '\0') {
        const char *entry_end = strchr(cursor, '&');
        if (entry_end == NULL) entry_end = cursor + strlen(cursor);
        const char *equal = memchr(cursor, '=', (size_t)(entry_end - cursor));
        if (equal != NULL && (size_t)(equal - cursor) == key_len && memcmp(cursor, key, key_len) == 0) {
            if (value_size == 0U) return true;
            const char *read = equal + 1;
            size_t used = 0;
            while (read < entry_end && used + 1U < value_size) {
                if (*read == '+') { value[used++] = ' '; ++read; }
                else if (*read == '%' && read + 2 < entry_end) {
                    const int high = hex_value(read[1]);
                    const int low = hex_value(read[2]);
                    if (high >= 0 && low >= 0) { value[used++] = (char)((high << 4) | low); read += 3; }
                    else value[used++] = *read++;
                } else value[used++] = *read++;
            }
            value[used] = '\0';
            return true;
        }
        cursor = *entry_end == '&' ? entry_end + 1 : entry_end;
    }
    if (value_size > 0U) value[0] = '\0';
    return false;
}

static bool is_list_separator(char c)
{
    return c == ',' || c == ';' || c == '\n' || c == '\r' || c == '\t' || c == ' ';
}

static bool token_equals_ci(const char *token, size_t token_len, const char *name)
{
    if (token_len != strlen(name)) return false;
    for (size_t i = 0; i < token_len; ++i)
        if (tolower((unsigned char)token[i]) != tolower((unsigned char)name[i])) return false;
    return true;
}

static bool list_contains_ci(const char *list, const char *name)
{
    const char *cursor = list;
    while (*cursor != '\0') {
        while (*cursor != '\0' && is_list_separator(*cursor)) ++cursor;
        const char *start = cursor;
        while (*cursor != '\0' && !is_list_separator(*cursor)) ++cursor;
        if (cursor > start && token_equals_ci(start, (size_t)(cursor - start), name)) return true;
    }
    return false;
}

static esp_err_t set_list_name(char *list, size_t capacity, const char *name, bool present)
{
    char *rebuilt = portal_calloc(1, capacity);
    if (rebuilt == NULL) return ESP_ERR_NO_MEM;
    size_t used = 0;
    bool found = false;
    const char *cursor = list;
    while (*cursor != '\0') {
        while (*cursor != '\0' && is_list_separator(*cursor)) ++cursor;
        const char *start = cursor;
        while (*cursor != '\0' && !is_list_separator(*cursor)) ++cursor;
        const size_t length = (size_t)(cursor - start);
        if (length == 0U) continue;
        if (token_equals_ci(start, length, name)) { found = true; if (!present) continue; }
        if (used != 0U) rebuilt[used++] = '\n';
        if (used + length >= capacity) { free(rebuilt); return ESP_ERR_NO_MEM; }
        memcpy(rebuilt + used, start, length);
        used += length;
    }
    if (present && !found) {
        const size_t length = strlen(name);
        if (used != 0U) rebuilt[used++] = '\n';
        if (used + length >= capacity) { free(rebuilt); return ESP_ERR_NO_MEM; }
        memcpy(rebuilt + used, name, length);
        used += length;
    }
    rebuilt[used] = '\0';
    strlcpy(list, rebuilt, capacity);
    free(rebuilt);
    return ESP_OK;
}

static void format_bytes(uint64_t bytes, char *buffer, size_t buffer_size)
{
    if (bytes >= 1024ULL * 1024ULL) snprintf(buffer, buffer_size, "%.2f MiB", (double)bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024ULL) snprintf(buffer, buffer_size, "%.2f KiB", (double)bytes / 1024.0);
    else snprintf(buffer, buffer_size, "%llu B", (unsigned long long)bytes);
}

static void color_hex(const app_led_profile_t *profile, bool second, char output[8])
{
    const uint8_t r = second ? profile->color_b_r : profile->color_a_r;
    const uint8_t g = second ? profile->color_b_g : profile->color_a_g;
    const uint8_t b = second ? profile->color_b_b : profile->color_a_b;
    snprintf(output, 8, "#%02x%02x%02x", r, g, b);
}

static bool parse_color(const char *text, uint8_t *r, uint8_t *g, uint8_t *b)
{
    if (text == NULL || strlen(text) != 7U || text[0] != '#') return false;
    int v[6];
    for (size_t i = 0; i < 6U; ++i) { v[i] = hex_value(text[i + 1U]); if (v[i] < 0) return false; }
    *r = (uint8_t)((v[0] << 4) | v[1]); *g = (uint8_t)((v[2] << 4) | v[3]); *b = (uint8_t)((v[4] << 4) | v[5]);
    return true;
}

static esp_err_t send_chunk(httpd_req_t *request, const char *text)
{
    return httpd_resp_send_chunk(request, text, HTTPD_RESP_USE_STRLEN);
}

static bool require_ap(httpd_req_t *request)
{
    if (network_manager_ap_active()) return true;
    (void)httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "management is available only in AP mode");
    return false;
}

static char *read_post_body(httpd_req_t *request)
{
    if (request->content_len <= 0 || request->content_len > POST_BODY_MAX) return NULL;
    char *body = portal_calloc(1, (size_t)request->content_len + 1U);
    if (body == NULL) return NULL;
    int received = 0;
    while (received < request->content_len) {
        const int result = httpd_req_recv(request, body + received, request->content_len - received);
        if (result == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (result <= 0) { free(body); return NULL; }
        received += result;
    }
    return body;
}

static esp_err_t redirect_to(httpd_req_t *request, const char *location)
{
    httpd_resp_set_status(request, "303 See Other");
    httpd_resp_set_hdr(request, "Location", location);
    return httpd_resp_send(request, "", 0);
}

static esp_err_t background_handler(httpd_req_t *request)
{
    httpd_resp_set_type(request, "image/webp");
    httpd_resp_set_hdr(request, "Cache-Control", "public, max-age=86400");
    const size_t length = portal_bg_size;
    for (size_t offset = 0; offset < length;) {
        const size_t chunk = length - offset > 4096U ? 4096U : length - offset;
        const esp_err_t err = httpd_resp_send_chunk(request, (const char *)portal_bg_data + offset, chunk);
        if (err != ESP_OK) return err;
        offset += chunk;
    }
    return httpd_resp_send_chunk(request, NULL, 0);
}

static esp_err_t root_handler(httpd_req_t *request)
{
    esp_err_t result = ESP_OK;
    app_settings_t *settings = portal_calloc(1, sizeof(*settings));
    world_admin_status_t *storage = portal_calloc(1, sizeof(*storage));
    char *escaped_whitelist = portal_calloc(1, APP_WHITELIST_TEXT_MAX * 6U + 1U);
    char *escaped_banlist = portal_calloc(1, APP_BANLIST_TEXT_MAX * 6U + 1U);
    char *scratch = portal_calloc(1, PORTAL_SCRATCH_SIZE);
    if (settings == NULL || storage == NULL || escaped_whitelist == NULL || escaped_banlist == NULL || scratch == NULL) {
        result = httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        goto cleanup;
    }

    app_settings_get(settings);
    const esp_err_t status_err = world_admin_get_status(storage);
    html_escape(settings->whitelist, escaped_whitelist, APP_WHITELIST_TEXT_MAX * 6U + 1U);
    html_escape(settings->banlist, escaped_banlist, APP_BANLIST_TEXT_MAX * 6U + 1U);
    char escaped_ssid[APP_WIFI_SSID_MAX * 6U + 1U];
    html_escape(settings->wifi_ssid, escaped_ssid, sizeof(escaped_ssid));

    const double block_percent = storage->total_block_slots == 0U ? 0.0 : (double)storage->used_block_slots * 100.0 / storage->total_block_slots;
    const uint64_t volume_used = storage->volume_total_bytes >= storage->volume_free_bytes ? storage->volume_total_bytes - storage->volume_free_bytes : 0U;
    const double volume_percent = storage->volume_total_bytes == 0U ? 0.0 : (double)volume_used * 100.0 / storage->volume_total_bytes;
    char total_text[32], used_text[32], world_text[32];
    format_bytes(storage->volume_total_bytes, total_text, sizeof(total_text));
    format_bytes(volume_used, used_text, sizeof(used_text));
    format_bytes(storage->world_file_bytes, world_text, sizeof(world_text));

    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    if ((result = send_chunk(request, PAGE_HEAD)) != ESP_OK) goto cleanup;

    snprintf(scratch, PORTAL_SCRATCH_SIZE,
        "<section id='overview' class='panel hero glass'><div class='eyebrow'>AP CONTROL PLANE</div>"
        "<h1 data-zh='Bareiron 管理中心' data-en='Bareiron Control Center'>Bareiron 管理中心</h1>"
        "<p data-zh='独立 AP 启动模式下，Minecraft 服务不会运行，因此可以安全管理玩家、世界、访问规则和灯光曲线。' data-en='Minecraft is stopped during the isolated AP boot, so player saves, world data, access rules and lighting curves can be managed safely.'>独立 AP 启动模式下，Minecraft 服务不会运行，因此可以安全管理玩家、世界、访问规则和灯光曲线。</p>"
        "<div class='grid'><div class='card'><div class='metric-label' data-zh='已保存玩家' data-en='Saved players'>已保存玩家</div><div class='metric-value'>%u / %d</div></div>"
        "<div class='card'><div class='metric-label' data-zh='世界修改槽' data-en='World change slots'>世界修改槽</div><div class='metric-value'>%.2f%%</div></div>"
        "<div class='card'><div class='metric-label' data-zh='NAND 已用' data-en='NAND used'>NAND 已用</div><div class='metric-value'>%.2f%%</div></div></div></section>",
        storage->saved_player_count, APP_MAX_PLAYERS_HARD, block_percent, volume_percent);
    if ((result = send_chunk(request, scratch)) != ESP_OK) goto cleanup;

    if ((result = send_chunk(request,
        "<section id='players' class='panel glass'><div class='section-title'><div><h2 data-zh='玩家管理' data-en='Player management'>玩家管理</h2>"
        "<p data-zh='可单独或批量删除存档、封禁或解封玩家。封禁优先于白名单。' data-en='Delete saves individually or in bulk, and ban or unban players. Bans override the whitelist.'>可单独或批量删除存档、封禁或解封玩家。封禁优先于白名单。</p></div><span class='pill'>world.bin</span></div>"
        "<div class='actions'><button class='ghost' onclick=\"playerAction('delete')\" data-zh='删除所选' data-en='Delete selected'>删除所选</button>"
        "<button class='ghost' onclick=\"playerAction('ban')\" data-zh='封禁所选' data-en='Ban selected'>封禁所选</button>"
        "<button class='ghost' onclick=\"playerAction('unban')\" data-zh='解封所选' data-en='Unban selected'>解封所选</button>"
        "<button class='danger' onclick=\"playerAction('ban_delete')\" data-zh='封禁并删除' data-en='Ban & delete'>封禁并删除</button>"
        "<button class='danger' onclick=\"playerAction('delete_all',65535)\" data-zh='删除全部玩家' data-en='Delete all players'>删除全部玩家</button></div><br>"
        "<div class='table-wrap'><table><thead><tr><th>✓</th><th data-zh='玩家' data-en='Player'>玩家</th><th>UUID</th><th data-zh='位置' data-en='Position'>位置</th><th data-zh='状态' data-en='Status'>状态</th><th data-zh='操作' data-en='Actions'>操作</th></tr></thead><tbody>")) != ESP_OK) goto cleanup;

    if (storage->saved_player_count == 0U) {
        if ((result = send_chunk(request, "<tr><td colspan='6' data-zh='当前没有已保存玩家。' data-en='No saved players.'>当前没有已保存玩家。</td></tr>")) != ESP_OK) goto cleanup;
    }
    for (uint8_t index = 0; index < storage->saved_player_count; ++index) {
        const world_admin_player_summary_t *player = &storage->players[index];
        char escaped_name[WORLD_ADMIN_PLAYER_NAME_MAX * 6U + 1U];
        char ban_button[260] = {0};
        html_escape(player->name, escaped_name, sizeof(escaped_name));
        const bool banned = player->has_username && list_contains_ci(settings->banlist, player->name);
        const unsigned mask = 1U << player->slot_index;
        if (player->has_username) {
            snprintf(ban_button, sizeof(ban_button),
                     banned ? "<button class='ghost' onclick=\"playerAction('unban',%u)\" data-zh='解封' data-en='Unban'>解封</button>"
                            : "<button class='ghost' onclick=\"playerAction('ban',%u)\" data-zh='封禁' data-en='Ban'>封禁</button>", mask);
        }
        const char *status_badge = banned
            ? "<span class='pill on' data-zh='已封禁' data-en='Banned'>已封禁</span>"
            : "<span class='pill' data-zh='允许' data-en='Allowed'>允许</span>";
        snprintf(scratch, PORTAL_SCRATCH_SIZE,
            "<tr><td><input class='player-select' type='checkbox' data-slot='%u'></td><td><b>%s</b><br><span class='hint'>slot %u · HP %u · food %u</span></td>"
            "<td><code>%s</code></td><td>%d / %u / %d</td><td>%s</td>"
            "<td><div class='actions'><button class='ghost' onclick=\"playerAction('delete',%u)\" data-zh='删除' data-en='Delete'>删除</button>%s</div></td></tr>",
            player->slot_index, escaped_name, player->slot_index, player->health, player->hunger,
            player->uuid, player->x, player->y, player->z, status_badge, mask, ban_button);
        if ((result = send_chunk(request, scratch)) != ESP_OK) goto cleanup;
    }
    if ((result = send_chunk(request,
        "</tbody></table></div><p class='hint' data-zh='删除会原子替换 world.bin，并保留上一份 world.bin.bak。没有用户名的损坏槽位可以删除，但不能按名字封禁。' data-en='Deletion atomically replaces world.bin and keeps world.bin.bak. A damaged slot without a username can be deleted but cannot be banned by name.'>删除会原子替换 world.bin，并保留上一份 world.bin.bak。没有用户名的损坏槽位可以删除，但不能按名字封禁。</p></section>")) != ESP_OK) goto cleanup;

    if ((result = send_chunk(request,
        "<section id='lighting' class='panel glass'><div class='section-title'><div><h2 data-zh='在线人数灯光曲线' data-en='Player-count lighting curve'>在线人数灯光曲线</h2>"
        "<p data-zh='只需定义关键人数。未定义人数会在最近的两个关键点之间，对颜色、亮度、波动强度和周期进行线性平滑插值。' data-en='Define only key player counts. Undefined counts linearly interpolate colors, brightness, wave strength and period between the nearest key points.'>只需定义关键人数。未定义人数会在最近的两个关键点之间，对颜色、亮度、波动强度和周期进行线性平滑插值。</p></div></div>"
        "<form method='post' action='/lighting/save'><div class='table-wrap'><table class='profile-table'><thead><tr><th data-zh='人数' data-en='Players'>人数</th><th data-zh='关键点' data-en='Key point'>关键点</th><th data-zh='颜色 A' data-en='Color A'>颜色 A</th><th data-zh='颜色 B' data-en='Color B'>颜色 B</th><th data-zh='亮度 %' data-en='Brightness %'>亮度 %</th><th data-zh='波动 %' data-en='Wave %'>波动 %</th><th data-zh='周期 ms' data-en='Period ms'>周期 ms</th><th data-zh='预览' data-en='Preview'>预览</th></tr></thead><tbody>")) != ESP_OK) goto cleanup;

    for (int count = 0; count < APP_LED_PROFILE_COUNT; ++count) {
        const app_led_profile_t *profile = &settings->led_profiles[count];
        char a[8], b[8];
        color_hex(profile, false, a); color_hex(profile, true, b);
        const unsigned brightness = (unsigned)profile->brightness * 100U / 255U;
        const unsigned wave = (unsigned)profile->wave_strength * 100U / 255U;
        snprintf(scratch, PORTAL_SCRATCH_SIZE,
            "<tr><td><b>%d</b></td><td><input id='def-%d' name='led_defined_%d' type='checkbox' %s onchange='syncProfile(%d)'></td>"
            "<td><input id='a-%d' data-profile='%d' name='led_a_%d' type='color' value='%s' oninput='syncProfile(%d)'></td>"
            "<td><input id='b-%d' data-profile='%d' name='led_b_%d' type='color' value='%s' oninput='syncProfile(%d)'></td>"
            "<td><input data-profile='%d' name='led_brightness_%d' type='number' min='0' max='100' value='%u'></td>"
            "<td><input data-profile='%d' name='led_wave_%d' type='number' min='0' max='100' value='%u'></td>"
            "<td><input data-profile='%d' name='led_period_%d' type='number' min='250' max='10000' step='50' value='%u'></td>"
            "<td><div id='preview-%d' class='preview'></div></td></tr>",
            count, count, count, profile->defined ? "checked" : "", count,
            count, count, count, a, count, count, count, count, b, count,
            count, count, brightness, count, count, wave, count, count, profile->period_ms, count);
        if ((result = send_chunk(request, scratch)) != ESP_OK) goto cleanup;
    }
    if ((result = send_chunk(request,
        "</tbody></table></div><p class='hint' data-zh='颜色 A 与 B 形成沿 9 颗 WS2812 移动的柔和波形。波动为 0% 时是纯色；周期越短移动越快。' data-en='Colors A and B form a soft travelling wave across the nine WS2812 LEDs. A 0% wave is solid; a shorter period moves faster.'>颜色 A 与 B 形成沿 9 颗 WS2812 移动的柔和波形。波动为 0% 时是纯色；周期越短移动越快。</p><button type='submit' data-zh='保存灯光曲线' data-en='Save lighting curve'>保存灯光曲线</button></form></section>")) != ESP_OK) goto cleanup;

    snprintf(scratch, PORTAL_SCRATCH_SIZE,
        "<section id='access' class='panel glass'><div class='section-title'><div><h2 data-zh='网络与访问控制' data-en='Network & access control'>网络与访问控制</h2>"
        "<p data-zh='保存后设备重启并退出一次性 AP 模式。封禁名单始终优先于白名单。' data-en='Saving reboots the device and exits the one-shot AP mode. The ban list always overrides the whitelist.'>保存后设备重启并退出一次性 AP 模式。封禁名单始终优先于白名单。</p></div></div>"
        "<form method='post' action='/settings/save'><div class='split'><div class='card'><label data-zh='Wi-Fi SSID' data-en='Wi-Fi SSID'>Wi-Fi SSID</label><input name='ssid' maxlength='%d' value='%s'>"
        "<label data-zh='Wi-Fi 密码（留空保持原密码）' data-en='Wi-Fi password (blank keeps current)'>Wi-Fi 密码（留空保持原密码）</label><input name='password' type='password' maxlength='%d'>"
        "<label><input name='clear_password' type='checkbox'> <span data-zh='清除已保存密码' data-en='Clear saved password'>清除已保存密码</span></label>"
        "<label data-zh='最大在线人数' data-en='Maximum online players'>最大在线人数</label><input name='max_players' type='number' min='1' max='%d' value='%u'>"
        "<label><input name='lights' type='checkbox' %s> <span data-zh='启用正常模式灯光' data-en='Enable normal-mode lighting'>启用正常模式灯光</span></label>"
        "<label><input name='buzzer' type='checkbox' %s> <span data-zh='启用加入/离开蜂鸣器' data-en='Enable join/leave buzzer'>启用加入/离开蜂鸣器</span></label></div>"
        "<div class='card'><label><input name='whitelist_enabled' type='checkbox' %s> <span data-zh='启用白名单' data-en='Enable whitelist'>启用白名单</span></label>"
        "<label data-zh='白名单用户名' data-en='Whitelisted usernames'>白名单用户名</label><textarea name='whitelist' maxlength='%d' data-ph-zh='每行一个用户名' data-ph-en='One username per line'>%s</textarea>"
        "<label data-zh='封禁用户名' data-en='Banned usernames'>封禁用户名</label><textarea name='banlist' maxlength='%d' data-ph-zh='每行一个用户名' data-ph-en='One username per line'>%s</textarea></div></div>"
        "<button type='submit' data-zh='保存并重启' data-en='Save & reboot'>保存并重启</button></form></section>",
        APP_WIFI_SSID_MAX, escaped_ssid, APP_WIFI_PASSWORD_MAX, APP_MAX_PLAYERS_HARD, settings->max_players,
        settings->lights_enabled ? "checked" : "", settings->buzzer_enabled ? "checked" : "",
        settings->whitelist_enabled ? "checked" : "", APP_WHITELIST_TEXT_MAX, escaped_whitelist,
        APP_BANLIST_TEXT_MAX, escaped_banlist);
    if ((result = send_chunk(request, scratch)) != ESP_OK) goto cleanup;

    snprintf(scratch, PORTAL_SCRATCH_SIZE,
        "<section id='world' class='panel glass'><div class='section-title'><div><h2 data-zh='世界与存储' data-en='World & storage'>世界与存储</h2>"
        "<p data-zh='W25N01GV 通过 Dhara 与 FATFS 提供逻辑存储。' data-en='W25N01GV provides logical storage through Dhara and FATFS.'>W25N01GV 通过 Dhara 与 FATFS 提供逻辑存储。</p></div><span class='pill %s'>%s</span></div>"
        "<div class='split'><div class='card'><b data-zh='世界修改槽' data-en='World change slots'>世界修改槽</b><div class='bar'><i style='width:%.2f%%'></i></div><div class='hint'>%lu / %lu · world.bin %s</div></div>"
        "<div class='card'><b data-zh='NAND 文件系统' data-en='NAND filesystem'>NAND 文件系统</b><div class='bar'><i style='width:%.2f%%'></i></div><div class='hint'>%s / %s</div></div></div>"
        "<form method='post' action='/world/clear' onsubmit='return confirmClear()'><button class='danger' type='submit' data-zh='一键清除世界（保留玩家）' data-en='Clear world, keep players'>一键清除世界（保留玩家）</button></form></section>",
        status_err == ESP_OK && storage->world_file_valid ? "on" : "", status_err == ESP_OK && storage->world_file_valid ? "READY" : "CHECK",
        block_percent, (unsigned long)storage->used_block_slots, (unsigned long)storage->total_block_slots, world_text,
        volume_percent, used_text, total_text);
    if ((result = send_chunk(request, scratch)) != ESP_OK) goto cleanup;

    if ((result = send_chunk(request,
        "<section id='backup' class='panel glass'><div class='section-title'><div><h2 data-zh='备份与恢复' data-en='Backup & restore'>备份与恢复</h2><p data-zh='世界和玩家使用独立、带版本与 CRC32 的导出格式。' data-en='World and player data use separate versioned exports protected by CRC32.'>世界和玩家使用独立、带版本与 CRC32 的导出格式。</p></div></div>"
        "<div class='split'><div class='card'><h3 data-zh='世界数据' data-en='World data'>世界数据</h3><a class='button ghost' href='/export/world' data-zh='导出世界' data-en='Export world'>导出世界</a><label data-zh='导入世界文件' data-en='Import world file'>导入世界文件</label><input id='world-file' type='file' accept='.bin,application/octet-stream'><button id='upload-world' onclick=\"uploadData('world','world-file')\" type='button' data-zh='导入并重启' data-en='Import & reboot'>导入并重启</button></div>"
        "<div class='card'><h3 data-zh='玩家数据' data-en='Player data'>玩家数据</h3><a class='button ghost' href='/export/players' data-zh='导出玩家' data-en='Export players'>导出玩家</a><label data-zh='导入玩家文件' data-en='Import player file'>导入玩家文件</label><input id='players-file' type='file' accept='.bin,application/octet-stream'><button id='upload-players' onclick=\"uploadData('players','players-file')\" type='button' data-zh='导入并重启' data-en='Import & reboot'>导入并重启</button></div></div></section>"
        "<section id='system' class='panel glass'><div class='section-title'><div><h2 data-zh='系统' data-en='System'>系统</h2><p data-zh='单次双击在 1 秒判定后切换灯光与蜂鸣器；1 秒内连续两次双击会重启进入此 AP 管理模式。' data-en='One double-tap toggles lighting and buzzer after the one-second window. Two double-taps within one second reboot into this AP dashboard.'>单次双击在 1 秒判定后切换灯光与蜂鸣器；1 秒内连续两次双击会重启进入此 AP 管理模式。</p></div></div>"
        "<div class='notice' data-zh='当前为独立 AP 启动：Minecraft TCP/25565 未运行，管理操作不会与游戏线程并发。' data-en='This is an isolated AP boot: Minecraft TCP/25565 is stopped, so management operations do not race the game thread.'>当前为独立 AP 启动：Minecraft TCP/25565 未运行，管理操作不会与游戏线程并发。</div><br>"
        "<form method='post' action='/system/reboot'><button class='ghost' type='submit' data-zh='立即重启到正常模式' data-en='Reboot to normal mode'>立即重启到正常模式</button></form></section>")) != ESP_OK) goto cleanup;

    if ((result = send_chunk(request, PAGE_SCRIPT)) != ESP_OK) goto cleanup;
    if ((result = send_chunk(request, "</main></div></body></html>")) != ESP_OK) goto cleanup;
    result = httpd_resp_send_chunk(request, NULL, 0);

cleanup:
    free(settings); free(storage); free(escaped_whitelist); free(escaped_banlist); free(scratch);
    return result;
}

static void restart_task(void *argument)
{
    (void)argument;
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

static esp_err_t send_restart_page(httpd_req_t *request, const char *zh, const char *en)
{
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    char response[900];
    snprintf(response, sizeof(response),
        "<!doctype html><meta charset='utf-8'><meta name='viewport' content='width=device-width'><style>body{margin:0;min-height:100vh;display:grid;place-items:center;font-family:system-ui;color:#f4fff9;background:linear-gradient(rgba(0,0,0,.68),rgba(0,0,0,.68)),url('/assets/bg.webp') center/cover}.x{padding:28px;border:1px solid rgba(244,255,249,.25);border-radius:22px;background:rgba(244,255,249,.10);backdrop-filter:blur(20px);max-width:620px}</style><div class='x'><h2>%s</h2><p>%s</p><p>设备将在约 1.5 秒后重启。 / The device will reboot in about 1.5 seconds.</p></div>", zh, en);
    const esp_err_t err = httpd_resp_send(request, response, HTTPD_RESP_USE_STRLEN);
    (void)xTaskCreate(restart_task, "admin_restart", 2048, NULL, 2, NULL);
    return err;
}

static esp_err_t settings_save_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
    char *body = read_post_body(request);
    if (body == NULL) return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "invalid form body");

    app_settings_t previous, updated;
    app_settings_get(&previous);
    updated = previous;
    char *value = portal_calloc(1, APP_WHITELIST_TEXT_MAX + 1U);
    if (value == NULL) { free(body); return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory"); }

    if (form_value(body, "ssid", value, APP_WIFI_SSID_MAX + 1U)) strlcpy(updated.wifi_ssid, value, sizeof(updated.wifi_ssid));
    const bool ssid_changed = strcmp(previous.wifi_ssid, updated.wifi_ssid) != 0;
    if (form_value(body, "clear_password", value, 2U)) updated.wifi_password[0] = '\0';
    else if (form_value(body, "password", value, APP_WIFI_PASSWORD_MAX + 1U)) {
        if (value[0] != '\0') strlcpy(updated.wifi_password, value, sizeof(updated.wifi_password));
        else if (ssid_changed) updated.wifi_password[0] = '\0';
    }
    updated.lights_enabled = form_value(body, "lights", value, 2U);
    updated.buzzer_enabled = form_value(body, "buzzer", value, 2U);
    updated.whitelist_enabled = form_value(body, "whitelist_enabled", value, 2U);
    if (form_value(body, "max_players", value, 16U)) {
        long parsed = strtol(value, NULL, 10);
        if (parsed < 1) parsed = 1;
        if (parsed > APP_MAX_PLAYERS_HARD) parsed = APP_MAX_PLAYERS_HARD;
        updated.max_players = (uint8_t)parsed;
    }
    if (form_value(body, "whitelist", value, APP_WHITELIST_TEXT_MAX + 1U)) strlcpy(updated.whitelist, value, sizeof(updated.whitelist));
    free(value);
    value = portal_calloc(1, APP_BANLIST_TEXT_MAX + 1U);
    if (value != NULL && form_value(body, "banlist", value, APP_BANLIST_TEXT_MAX + 1U)) strlcpy(updated.banlist, value, sizeof(updated.banlist));
    free(value); free(body);

    const esp_err_t err = app_settings_save(&updated);
    if (err != ESP_OK) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "failed to save settings");
    return send_restart_page(request, "设置已保存", "Settings saved");
}

static esp_err_t lighting_save_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
    char *body = read_post_body(request);
    if (body == NULL) return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "invalid lighting form");
    app_settings_t settings;
    app_settings_get(&settings);
    char key[48], value[32];
    for (int count = 0; count < APP_LED_PROFILE_COUNT; ++count) {
        app_led_profile_t *profile = &settings.led_profiles[count];
        snprintf(key, sizeof(key), "led_defined_%d", count);
        profile->defined = form_value(body, key, value, sizeof(value));
        snprintf(key, sizeof(key), "led_a_%d", count);
        if (form_value(body, key, value, sizeof(value))) (void)parse_color(value, &profile->color_a_r, &profile->color_a_g, &profile->color_a_b);
        snprintf(key, sizeof(key), "led_b_%d", count);
        if (form_value(body, key, value, sizeof(value))) (void)parse_color(value, &profile->color_b_r, &profile->color_b_g, &profile->color_b_b);
        snprintf(key, sizeof(key), "led_brightness_%d", count);
        if (form_value(body, key, value, sizeof(value))) {
            long percent = strtol(value, NULL, 10); if (percent < 0) percent = 0; if (percent > 100) percent = 100;
            profile->brightness = (uint8_t)(percent * 255L / 100L);
        }
        snprintf(key, sizeof(key), "led_wave_%d", count);
        if (form_value(body, key, value, sizeof(value))) {
            long percent = strtol(value, NULL, 10); if (percent < 0) percent = 0; if (percent > 100) percent = 100;
            profile->wave_strength = (uint8_t)(percent * 255L / 100L);
        }
        snprintf(key, sizeof(key), "led_period_%d", count);
        if (form_value(body, key, value, sizeof(value))) {
            long period = strtol(value, NULL, 10); if (period < 250) period = 250; if (period > 10000) period = 10000;
            profile->period_ms = (uint16_t)period;
        }
    }
    free(body);
    if (app_settings_save(&settings) != ESP_OK) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "failed to save lighting curve");
    ESP_LOGI(TAG, "player-count lighting curve saved");
    return redirect_to(request, "/#lighting");
}

static esp_err_t players_action_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
    char *body = read_post_body(request);
    if (body == NULL) return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "invalid player action");
    char action[24], value[32];
    if (!form_value(body, "action", action, sizeof(action)) || !form_value(body, "mask", value, sizeof(value))) {
        free(body); return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "missing player action fields");
    }
    free(body);
    uint16_t mask = (uint16_t)(strtoul(value, NULL, 10) & 0xFFFFU);
    if (strcmp(action, "delete_all") == 0) mask = 0xFFFFU;
    if (mask == 0U) return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "empty player selection");

    const bool do_delete = strcmp(action, "delete") == 0 || strcmp(action, "delete_all") == 0 || strcmp(action, "ban_delete") == 0;
    const bool do_ban = strcmp(action, "ban") == 0 || strcmp(action, "ban_delete") == 0;
    const bool do_unban = strcmp(action, "unban") == 0;
    if (!do_delete && !do_ban && !do_unban) return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "unknown player action");

    world_admin_status_t *status = portal_calloc(1, sizeof(*status));
    app_settings_t *settings = portal_calloc(1, sizeof(*settings));
    if (status == NULL || settings == NULL) { free(status); free(settings); return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory"); }
    esp_err_t err = world_admin_get_status(status);
    app_settings_get(settings);
    if (err == ESP_OK && (do_ban || do_unban)) {
        for (uint8_t i = 0; i < status->saved_player_count; ++i) {
            const world_admin_player_summary_t *player = &status->players[i];
            if ((mask & (uint16_t)(1U << player->slot_index)) == 0U || !player->has_username) continue;
            err = set_list_name(settings->banlist, sizeof(settings->banlist), player->name, do_ban);
            if (err != ESP_OK) break;
        }
        if (err == ESP_OK) err = app_settings_save(settings);
    }
    if (err == ESP_OK && do_delete) err = world_admin_delete_players(mask);
    free(status); free(settings);
    if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
        ESP_LOGE(TAG, "player action %s failed: %s", action, esp_err_to_name(err));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "player action failed");
    }
    return redirect_to(request, "/#players");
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
    const esp_err_t err = world_admin_receive_import(request, WORLD_ADMIN_DATASET_WORLD);
    if (err != ESP_OK) return err;
    return send_restart_page(request, "世界导入文件校验成功", "World import verified");
}

static esp_err_t import_players_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
    const esp_err_t err = world_admin_receive_import(request, WORLD_ADMIN_DATASET_PLAYERS);
    if (err != ESP_OK) return err;
    return send_restart_page(request, "玩家导入文件校验成功", "Player import verified");
}

static esp_err_t clear_world_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
    if (world_admin_schedule_clear_world() != ESP_OK) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "cannot schedule world clear");
    return send_restart_page(request, "世界清除任务已安排，玩家资料将保留", "World clear scheduled; player data is preserved");
}

static esp_err_t reboot_handler(httpd_req_t *request)
{
    if (!require_ap(request)) return ESP_OK;
    return send_restart_page(request, "正在重启到正常模式", "Rebooting to normal mode");
}

esp_err_t web_portal_start(void)
{
    if (s_server != NULL) return ESP_OK;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 24;
    config.stack_size = PORTAL_HTTP_STACK_SIZE;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 30;
    config.send_wait_timeout = 30;
    esp_err_t err = httpd_start(&s_server, &config);
    if (err != ESP_OK) return err;

    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = root_handler},
        {.uri = "/assets/bg.webp", .method = HTTP_GET, .handler = background_handler},
        {.uri = "/settings/save", .method = HTTP_POST, .handler = settings_save_handler},
        {.uri = "/lighting/save", .method = HTTP_POST, .handler = lighting_save_handler},
        {.uri = "/players/action", .method = HTTP_POST, .handler = players_action_handler},
        {.uri = "/export/world", .method = HTTP_GET, .handler = export_world_handler},
        {.uri = "/export/players", .method = HTTP_GET, .handler = export_players_handler},
        {.uri = "/import/world", .method = HTTP_POST, .handler = import_world_handler},
        {.uri = "/import/players", .method = HTTP_POST, .handler = import_players_handler},
        {.uri = "/world/clear", .method = HTTP_POST, .handler = clear_world_handler},
        {.uri = "/system/reboot", .method = HTTP_POST, .handler = reboot_handler},
        {.uri = "/generate_204", .method = HTTP_GET, .handler = root_handler},
        {.uri = "/gen_204", .method = HTTP_GET, .handler = root_handler},
        {.uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = root_handler},
        {.uri = "/ncsi.txt", .method = HTTP_GET, .handler = root_handler},
        {.uri = "/connecttest.txt", .method = HTTP_GET, .handler = root_handler},
        {.uri = "/redirect", .method = HTTP_GET, .handler = root_handler},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) {
        err = httpd_register_uri_handler(s_server, &routes[i]);
        if (err != ESP_OK) { httpd_stop(s_server); s_server = NULL; return err; }
    }
    ESP_LOGI(TAG, "bilingual glass AP dashboard started");
    return ESP_OK;
}
