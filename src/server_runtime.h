#pragma once

#include <stdint.h>
#include "esp_err.h"

esp_err_t server_runtime_start(void);
uint8_t server_runtime_player_count(void);
