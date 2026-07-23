#pragma once

#include <stdbool.h>
#include "esp_err.h"

esp_err_t external_world_init(void);
bool external_world_is_ready(void);
const char *external_world_mount_path(void);
