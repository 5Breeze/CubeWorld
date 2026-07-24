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
#define AP_GESTURE_WINDOW_US     (1000LL * 1000LL)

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

static bool read_double_tap_event(void)
{
    uint8_t tap_src = 0;
    return read_reg(REG_TAP_SRC, &tap_src) == ESP_OK &&
           (tap_src & TAP_SRC_DOUBLE_TAP) != 0;
}

static void toggle_feedback_outputs(void)
{
    app_settings_t settings;
    app_settings_get(&settings);

    /* Treat lights and buzzer as one gesture-controlled group.  If either
     * setting was changed independently on the web page, a gesture restores
     * the group to a deterministic state: fully on unless both were on. */
    const bool enable = !(settings.lights_enabled && settings.buzzer_enabled);
    settings.lights_enabled = enable;
    settings.buzzer_enabled = enable;

    const esp_err_t err = app_settings_save(&settings);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "single double-tap: lights and buzzer %s",
                 enable ? "enabled" : "disabled");
    } else {
        ESP_LOGE(TAG, "failed to persist light/buzzer state: %s",
                 esp_err_to_name(err));
    }
}

static TickType_t remaining_window_ticks(int64_t deadline_us)
{
    const int64_t remaining_us = deadline_us - esp_timer_get_time();
    if (remaining_us <= 0) {
        return 0;
    }

    const uint64_t remaining_ms =
        ((uint64_t)remaining_us + 999ULL) / 1000ULL;
    TickType_t ticks = pdMS_TO_TICKS(remaining_ms);
    return ticks == 0 ? 1 : ticks;
}

static void gesture_task(void *argument)
{
    (void)argument;

    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!read_double_tap_event()) {
            continue;
        }

        /* Do not toggle immediately.  Waiting until the one-second window
         * closes lets two consecutive double-taps mean only "enter AP", so
         * the user's light/buzzer preference is not changed accidentally. */
        const int64_t deadline_us = esp_timer_get_time() +
                                    AP_GESTURE_WINDOW_US;
        bool request_ap = false;
        ESP_LOGI(TAG,
                 "first double-tap: waiting 1 second for a second double-tap");

        while (true) {
            const TickType_t wait_ticks = remaining_window_ticks(deadline_us);
            if (wait_ticks == 0 ||
                ulTaskNotifyTake(pdTRUE, wait_ticks) == 0) {
                break;
            }

            if (read_double_tap_event()) {
                request_ap = true;
                break;
            }
        }

        if (request_ap) {
            ESP_LOGI(TAG, "second double-tap within 1 second: scheduling AP reboot");
            network_manager_request_ap();
        } else {
            toggle_feedback_outputs();
        }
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

    if (xTaskCreate(gesture_task, "lis2dw_gesture", 6144, NULL, 6, &s_task) != pdPASS) {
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
