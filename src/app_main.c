#include <inttypes.h>

#include "app_settings.h"
#include "esp_check.h"
#include "buzzer.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "external_world.h"
#include "lis2dw12.h"
#include "network_manager.h"
#include "nvs_flash.h"
#include "status_led.h"
#include "world_admin.h"

static const char *TAG = "app";

static esp_err_t initialize_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "NVS erase failed");
        err = nvs_flash_init();
    }
    return err;
}

void app_main(void)
{
    ESP_ERROR_CHECK(initialize_nvs());
    ESP_ERROR_CHECK(app_settings_init());

    size_t psram_size = esp_psram_get_size();
    size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "ESP32-S3 N16R8 boot: PSRAM size=%u, free=%u",
             (unsigned)psram_size, (unsigned)psram_free);
    if (psram_size == 0) {
        ESP_LOGE(TAG, "octal PSRAM was not initialized; check N16R8 module and sdkconfig");
    }

    ESP_ERROR_CHECK(status_led_init());
    ESP_ERROR_CHECK(buzzer_init());

    esp_err_t world_err = external_world_init();
    if (world_err == ESP_OK) {
        const esp_err_t admin_err = world_admin_apply_pending();
        if (admin_err != ESP_OK) {
            ESP_LOGE(TAG, "pending world management action failed: %s",
                     esp_err_to_name(admin_err));
            world_err = admin_err;
        }
    }
    if (world_err != ESP_OK) {
        ESP_LOGE(TAG, "external NAND world volume unavailable or unsafe: %s",
                 esp_err_to_name(world_err));
        ESP_LOGE(TAG, "AP management remains available, but the server will not start");
    }

    ESP_ERROR_CHECK(network_manager_init());

    esp_err_t lis_err = lis2dw12_init();
    if (lis_err != ESP_OK) {
        ESP_LOGE(TAG, "LIS2DW12 unavailable: %s", esp_err_to_name(lis_err));
    }
}
