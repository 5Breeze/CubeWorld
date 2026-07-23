#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

esp_err_t status_led_init(void);
void status_led_set_ap_mode(bool enabled);
void status_led_set_player_count(uint8_t count);
