#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_http_server.h"

#define WORLD_ADMIN_MAX_PLAYERS 16
#define WORLD_ADMIN_PLAYER_NAME_MAX 16

typedef enum {
    WORLD_ADMIN_DATASET_WORLD = 0,
    WORLD_ADMIN_DATASET_PLAYERS = 1,
} world_admin_dataset_t;

typedef struct {
    uint8_t slot_index;
    bool has_username;
    char name[WORLD_ADMIN_PLAYER_NAME_MAX + 1];
    char uuid[37];
    int16_t x;
    uint8_t y;
    int16_t z;
    uint8_t health;
    uint8_t hunger;
} world_admin_player_summary_t;

typedef struct {
    bool volume_ready;
    bool world_file_present;
    bool world_file_valid;
    uint64_t volume_total_bytes;
    uint64_t volume_free_bytes;
    uint64_t world_file_bytes;
    uint32_t used_block_slots;
    uint32_t total_block_slots;
    uint8_t saved_player_count;
    world_admin_player_summary_t players[WORLD_ADMIN_MAX_PLAYERS];
} world_admin_status_t;

/* Apply a previously scheduled clear/import operation before Bareiron starts. */
esp_err_t world_admin_apply_pending(void);

/* False only when a pending storage operation failed during this boot. */
bool world_admin_storage_safe(void);

/* Read the last committed world.bin snapshot and FATFS usage information. */
esp_err_t world_admin_get_status(world_admin_status_t *status);

/* Stream a versioned, CRC-protected export to the HTTP client. */
esp_err_t world_admin_send_export(httpd_req_t *request,
                                  world_admin_dataset_t dataset);

/* Receive, verify, and schedule a versioned import for the next reboot. */
esp_err_t world_admin_receive_import(httpd_req_t *request,
                                     world_admin_dataset_t dataset);

/* Schedule clearing block changes while preserving saved players. */
esp_err_t world_admin_schedule_clear_world(void);

/* Atomically delete selected saved-player slots while AP mode is active. */
esp_err_t world_admin_delete_players(uint16_t slot_mask);

size_t world_admin_world_payload_size(void);
size_t world_admin_players_payload_size(void);
