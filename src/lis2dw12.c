#include "lis2dw12.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app_settings.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "network_manager.h"

#define REG_WHO_AM_I             0x0F
#define REG_CTRL1                0x20
#define REG_CTRL2                0x21
#define REG_CTRL4_INT1_PAD_CTRL  0x23
#define REG_CTRL6                0x25
#define REG_TAP_THS_X            0x30
#define REG_TAP_THS_Y            0x31
#define REG_TAP_THS_Z            0x32
#define REG_INT_DUR              0x33
#define REG_WAKE_UP_THS          0x34
#define REG_TAP_SRC              0x39
#define REG_CTRL7                0x3F

#define LIS2DW_WHO_AM_I_VALUE    0x44
#define TAP_SRC_DOUBLE_TAP       (1U << 4)
#define AP_GESTURE_WINDOW_US     (2500LL * 1000LL)

static const char *TAG = "lis2dw12";
static TaskHandle_t s_task;
static uint8_t s_address = BOARD_LIS2DW_ADDRESS_PRIMARY;

static esp_err_t write_reg(uint8_t reg, uint8_t value)
{
    uint8_t data[2] = {reg, value};
    return i2c_master_write_to_device(BOARD_I2C_PORT, s_address,
                                      data, sizeof(data), pdMS_TO_TICKS(50));
}

static esp_err_t read_reg(uint8_t reg, uint8_t *value)
{
    return i2c_master_write_read_device(BOARD_I2C_PORT, s_address,
                                        &reg, 1, value, 1, pdMS_TO_TICKS(50));
}

static void IRAM_ATTR int1_isr(void *argument)
{
    (void)argument;
    BaseType_t higher_priority_woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_task, &higher_priority_woken);
    if (higher_priority_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

static void gesture_task(void *argument)
{
    (void)argument;
    int64_t last_double_tap_us = 0;

    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint8_t tap_src = 0;
        if (read_reg(REG_TAP_SRC, &tap_src) != ESP_OK ||
            (tap_src & TAP_SRC_DOUBLE_TAP) == 0) {
            continue;
        }

        const int64_t now = esp_timer_get_time();
        if (last_double_tap_us != 0 &&
            now - last_double_tap_us <= AP_GESTURE_WINDOW_US) {
            last_double_tap_us = 0;
            ESP_LOGI(TAG, "second double-tap: entering AP mode");
            network_manager_request_ap();
            continue;
        }

        app_settings_t settings;
        app_settings_get(&settings);
        esp_err_t err = ESP_OK;
        if (settings.lights_enabled) {
            err = app_settings_set_lights_enabled(false);
        }
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "double-tap: lights disabled");
        } else {
            ESP_LOGE(TAG, "failed to persist light state: %s", esp_err_to_name(err));
        }
        last_double_tap_us = now;
    }
}

static esp_err_t detect_sensor(void)
{
    const uint8_t addresses[] = {
        BOARD_LIS2DW_ADDRESS_PRIMARY,
        BOARD_LIS2DW_ADDRESS_ALT,
    };
    esp_err_t last_bus_error = ESP_ERR_NOT_FOUND;
    bool received_response = false;

    for (size_t i = 0; i < sizeof(addresses) / sizeof(addresses[0]); ++i) {
        s_address = addresses[i];
        uint8_t who_am_i = 0;
        esp_err_t err = read_reg(REG_WHO_AM_I, &who_am_i);
        if (err != ESP_OK) {
            last_bus_error = err;
            continue;
        }
        received_response = true;
        if (who_am_i == LIS2DW_WHO_AM_I_VALUE) {
            ESP_LOGI(TAG, "detected LIS2DW12 at I2C address 0x%02X", s_address);
            return ESP_OK;
        }
        ESP_LOGW(TAG, "device at 0x%02X returned WHO_AM_I 0x%02X",
                 s_address, who_am_i);
    }
    return received_response ? ESP_ERR_NOT_FOUND : last_bus_error;
}

static esp_err_t configure_sensor(void)
{
    esp_err_t err = detect_sensor();
    if (err != ESP_OK) {
        return err;
    }

    /* Reboot register state, then apply ST's double-tap example settings. */
    err = write_reg(REG_CTRL2, 0x40);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(10));

    const struct {
        uint8_t reg;
        uint8_t value;
    } init_sequence[] = {
        {REG_CTRL1, 0x74},
        {REG_CTRL6, 0x04},
        {REG_TAP_THS_X, 0x0C},
        {REG_TAP_THS_Y, 0xEC},
        {REG_TAP_THS_Z, 0xEC},
        {REG_INT_DUR, 0x7F},
        {REG_WAKE_UP_THS, 0x80},
        {REG_CTRL4_INT1_PAD_CTRL, 0x08},
        {REG_CTRL7, 0x20},
    };

    for (size_t i = 0; i < sizeof(init_sequence) / sizeof(init_sequence[0]); ++i) {
        err = write_reg(init_sequence[i].reg, init_sequence[i].value);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "write register 0x%02X failed", init_sequence[i].reg);
            return err;
        }
    }
    uint8_t tap_source = 0;
    (void)read_reg(REG_TAP_SRC, &tap_source);
    return ESP_OK;
}

esp_err_t lis2dw12_init(void)
{
    const i2c_config_t i2c_cfg = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = BOARD_I2C_SDA,
        .scl_io_num = BOARD_I2C_SCL,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master = { .clk_speed = 400000 },
        .clk_flags = 0,
    };
    esp_err_t err = i2c_param_config(BOARD_I2C_PORT, &i2c_cfg);
    if (err != ESP_OK) {
        return err;
    }
    err = i2c_driver_install(BOARD_I2C_PORT, I2C_MODE_MASTER, 0, 0, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = configure_sensor();
    if (err != ESP_OK) {
        return err;
    }

    if (xTaskCreate(gesture_task, "lis2dw_gesture", 4096, NULL, 6, &s_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    const gpio_config_t gpio_cfg = {
        .pin_bit_mask = 1ULL << BOARD_LIS2DW_INT1,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_POSEDGE,
    };
    err = gpio_config(&gpio_cfg);
    if (err != ESP_OK) {
        return err;
    }
    err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = gpio_isr_handler_add(BOARD_LIS2DW_INT1, int1_isr, NULL);
    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG, "LIS2DW12 double-tap interrupt enabled on GPIO%d",
             BOARD_LIS2DW_INT1);
    return ESP_OK;
}
