#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "globals.h"

#define BAREIRON_STORAGE_PAGE_SIZE       2048U
#define BAREIRON_STORAGE_IO_BUFFER_SIZE  (32U * 1024U)
#define BAREIRON_STORAGE_ADMIN_DMA_SIZE  (32U * 1024U)

/*
 * Persistent layout:
 *   /world/world.bin  - compact base snapshot, kept compatible with Bareiron
 *   /world/world.log  - append-only 2 KiB journal pages
 *
 * The journal contains byte-range patches over the logical concatenation of
 * block_changes[] followed by player_data[].  Replaying it is idempotent.
 */
esp_err_t bareiron_storage_init(void);
void bareiron_storage_mark_blocks(int from, int to);
void bareiron_storage_mark_players(void);
void bareiron_storage_flush_on_interval(void);
esp_err_t bareiron_storage_flush(bool force_sync);
esp_err_t bareiron_storage_compact(void);

esp_err_t bareiron_storage_read_snapshot(BlockChange *blocks,
                                         PlayerData *players);
esp_err_t bareiron_storage_replace_snapshot(const BlockChange *blocks,
                                            const PlayerData *players);

size_t bareiron_storage_journal_bytes(void);
