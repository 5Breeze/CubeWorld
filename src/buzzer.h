#pragma once

#include "esp_err.h"

esp_err_t buzzer_init(void);
void buzzer_play_join(void);
void buzzer_play_leave(void);
