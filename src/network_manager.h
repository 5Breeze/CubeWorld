#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

esp_err_t network_manager_init(void);
/* Persist a one-shot AP boot request and restart the chip. */
void network_manager_request_ap(void);
bool network_manager_ap_active(void);
void network_manager_get_ip_string(char *buffer, size_t buffer_size);
