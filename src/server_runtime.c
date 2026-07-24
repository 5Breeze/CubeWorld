#include "server_runtime.h"

#include <stdbool.h>

#include "bareiron_esp.h"
#include "buzzer.h"
#include "esp_log.h"
#include "external_world.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "status_led.h"
#include "world_admin.h"

static const char *TAG = "server_runtime";
static SemaphoreHandle_t s_lock;
static bool s_started;
static volatile uint8_t s_player_count;

static void bareiron_task(void *argument)
{
    (void)argument;
    while (true) {
        ESP_LOGI(TAG, "starting bareiron Minecraft server on TCP/25565");
        bareiron_esp_run();
        ESP_LOGE(TAG, "bareiron server returned; retrying in 5 seconds");
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

static void player_monitor_task(void *argument)
{
    (void)argument;
    uint8_t previous = 0;
    while (true) {
        uint8_t current = bareiron_esp_player_count();
        s_player_count = current;
        status_led_set_player_count(current);
        if (current > previous) {
            for (uint8_t i = previous; i < current; ++i) {
                buzzer_play_join();
            }
            ESP_LOGI(TAG, "%u player(s) joined: %u online",
                     (unsigned)(current - previous), current);
        } else if (current < previous) {
            for (uint8_t i = current; i < previous; ++i) {
                buzzer_play_leave();
            }
            ESP_LOGI(TAG, "%u player(s) left: %u online",
                     (unsigned)(previous - current), current);
        }
        previous = current;
        vTaskDelay(pdMS_TO_TICKS(400));
    }
}

esp_err_t server_runtime_start(void)
{
    if (!external_world_is_ready() || !world_admin_storage_safe()) {
        ESP_LOGE(TAG, "world storage is unavailable or unsafe; server not started");
        return ESP_ERR_INVALID_STATE;
    }
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_started) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }

    TaskHandle_t monitor_handle = NULL;
    if (xTaskCreatePinnedToCore(player_monitor_task, "player_monitor", 4096,
                                NULL, 4, &monitor_handle, 1) != pdPASS) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(bareiron_task, "bareiron", 16384, NULL, 5,
                                NULL, 1) != pdPASS) {
        vTaskDelete(monitor_handle);
        xSemaphoreGive(s_lock);
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

uint8_t server_runtime_player_count(void)
{
    return s_player_count;
}
