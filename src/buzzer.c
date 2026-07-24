#include "buzzer.h"

#include <stddef.h>
#include <stdint.h>

#include "app_settings.h"
#include "board_pins.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define BUZZER_TIMER        LEDC_TIMER_0
#define BUZZER_CHANNEL      LEDC_CHANNEL_0
#define BUZZER_DUTY_BITS    LEDC_TIMER_10_BIT
#define BUZZER_DUTY         384U

typedef enum {
    MELODY_JOIN = 1,
    MELODY_LEAVE = 2,
} melody_id_t;

typedef struct {
    uint16_t frequency_hz;
    uint16_t duration_ms;
    uint16_t gap_ms;
} note_t;

static const char *TAG = "buzzer";
static QueueHandle_t s_queue;

static const note_t JOIN_MELODY[] = {
    {523, 100, 25}, {659, 100, 25}, {784, 120, 30}, {1047, 190, 0},
};

static const note_t LEAVE_MELODY[] = {
    {784, 120, 25}, {659, 120, 25}, {523, 210, 0},
};

static void silence(void)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, BUZZER_CHANNEL, 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, BUZZER_CHANNEL);
}

static void play_note(const note_t *note)
{
    if (note->frequency_hz == 0) {
        silence();
    } else {
        ledc_set_freq(LEDC_LOW_SPEED_MODE, BUZZER_TIMER, note->frequency_hz);
        ledc_set_duty(LEDC_LOW_SPEED_MODE, BUZZER_CHANNEL, BUZZER_DUTY);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, BUZZER_CHANNEL);
    }
    vTaskDelay(pdMS_TO_TICKS(note->duration_ms));
    silence();
    if (note->gap_ms > 0) {
        vTaskDelay(pdMS_TO_TICKS(note->gap_ms));
    }
}

static void play_melody(const note_t *notes, size_t count)
{
    app_settings_t settings;
    app_settings_get(&settings);
    if (!settings.buzzer_enabled) {
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        app_settings_get(&settings);
        if (!settings.buzzer_enabled) {
            silence();
            return;
        }
        play_note(&notes[i]);
    }
}

static void buzzer_task(void *argument)
{
    (void)argument;
    melody_id_t melody;
    while (true) {
        if (xQueueReceive(s_queue, &melody, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        switch (melody) {
            case MELODY_JOIN:
                play_melody(JOIN_MELODY, sizeof(JOIN_MELODY) / sizeof(JOIN_MELODY[0]));
                break;
            case MELODY_LEAVE:
                play_melody(LEAVE_MELODY, sizeof(LEAVE_MELODY) / sizeof(LEAVE_MELODY[0]));
                break;
            default:
                break;
        }
    }
}

esp_err_t buzzer_init(void)
{
    const ledc_timer_config_t timer_cfg = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = BUZZER_DUTY_BITS,
        .timer_num = BUZZER_TIMER,
        .freq_hz = 2000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    esp_err_t err = ledc_timer_config(&timer_cfg);
    if (err != ESP_OK) {
        return err;
    }

    const ledc_channel_config_t channel_cfg = {
        .gpio_num = BOARD_BUZZER,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = BUZZER_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = BUZZER_TIMER,
        .duty = 0,
        .hpoint = 0,
        .flags = { .output_invert = 0 },
    };
    err = ledc_channel_config(&channel_cfg);
    if (err != ESP_OK) {
        return err;
    }

    s_queue = xQueueCreate(APP_MAX_PLAYERS_HARD, sizeof(melody_id_t));
    if (s_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(buzzer_task, "buzzer", 5120, NULL, 3, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "initialized on GPIO%d", BOARD_BUZZER);
    return ESP_OK;
}

static void enqueue(melody_id_t melody)
{
    if (s_queue != NULL) {
        (void)xQueueSend(s_queue, &melody, 0);
    }
}

void buzzer_play_join(void)
{
    enqueue(MELODY_JOIN);
}

void buzzer_play_leave(void)
{
    enqueue(MELODY_LEAVE);
}
