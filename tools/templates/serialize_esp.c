#include "globals.h"

#ifdef SYNC_WORLD_TO_DISK

#include <stdio.h>

#include "bareiron_storage.h"
#include "registries.h"
#include "serialize.h"

int initSerializer(void)
{
    const esp_err_t err = bareiron_storage_init();
    if (err != ESP_OK) {
        printf("Failed to initialize optimized world storage: %s\n",
               esp_err_to_name(err));
        return 1;
    }

    block_changes_count = 0;
    for (int i = 0; i < MAX_BLOCK_CHANGES; ++i) {
        if (block_changes[i].block == 0xFFU) {
            continue;
        }
#ifdef ALLOW_CHESTS
        if (block_changes[i].block == B_chest) {
            i += 14;
        }
#endif
        if (i >= block_changes_count) {
            block_changes_count = i + 1;
        }
    }
    return 0;
}

void writeBlockChangesToDisk(int from, int to)
{
    bareiron_storage_mark_blocks(from, to);
}

void writePlayerDataToDisk(void)
{
    bareiron_storage_mark_players();
}

void writeDataToDiskOnInterval(void)
{
    bareiron_storage_flush_on_interval();
}

#ifdef ALLOW_CHESTS
void writeChestChangesToDisk(uint8_t *storage_ptr, uint8_t slot)
{
    const int index =
        (int)(storage_ptr - (uint8_t *)block_changes) /
        (int)sizeof(BlockChange) + (int)slot / 2;
    bareiron_storage_mark_blocks(index, index);
}
#endif

#endif
