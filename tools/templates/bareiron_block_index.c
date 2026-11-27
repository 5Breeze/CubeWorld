#include "bareiron_block_index.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "bareiron_chunk_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "globals.h"
#include "registries.h"

#define BLOCK_INDEX_BUCKETS 512U
#define BLOCK_INDEX_MASK (BLOCK_INDEX_BUCKETS - 1U)

static const char *TAG = "block_index";
static int16_t s_heads[BLOCK_INDEX_BUCKETS];
static int16_t *s_next;
static bool s_dirty = true;
static bool s_ready;
static bool s_logged;

static int16_t block_to_chunk(short coordinate)
{
    int value = coordinate;
    int chunk = value / 16;
    if (value < 0 && (value % 16) != 0) {
        --chunk;
    }
    return (int16_t)chunk;
}

static unsigned chunk_hash(int16_t chunk_x, int16_t chunk_z)
{
    uint32_t x = (uint16_t)chunk_x;
    uint32_t z = (uint16_t)chunk_z;
    uint32_t hash = x * 0x9E3779B1U;
    hash ^= z * 0x85EBCA77U;
    hash ^= hash >> 16;
    return (unsigned)(hash & BLOCK_INDEX_MASK);
}

static bool is_real_block_entry(int index)
{
    return index >= 0 && index < block_changes_count &&
           block_changes[index].block != 0xFFU;
}

static bool allocate_index(void)
{
    if (s_next != NULL) {
        return true;
    }

    s_next = heap_caps_malloc(sizeof(*s_next) * MAX_BLOCK_CHANGES,
                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_next == NULL) {
        return false;
    }
    return true;
}

static void rebuild_index(void)
{
    if (!s_dirty) {
        return;
    }

    memset(s_heads, 0xFF, sizeof(s_heads));
    s_ready = allocate_index();
    if (!s_ready) {
        s_dirty = false;
        if (!s_logged) {
            ESP_LOGW(TAG, "index allocation failed; using linear fallback");
            s_logged = true;
        }
        return;
    }
    memset(s_next, 0xFF, sizeof(*s_next) * MAX_BLOCK_CHANGES);

    for (int i = 0; i < block_changes_count && i < MAX_BLOCK_CHANGES; ++i) {
        if (!is_real_block_entry(i)) {
            continue;
        }

        const int16_t chunk_x = block_to_chunk(block_changes[i].x);
        const int16_t chunk_z = block_to_chunk(block_changes[i].z);
        const unsigned bucket = chunk_hash(chunk_x, chunk_z);
        s_next[i] = s_heads[bucket];
        s_heads[bucket] = (int16_t)i;

#ifdef ALLOW_CHESTS
        if (block_changes[i].block == B_chest) {
            i += 14;
        }
#endif
    }

    s_dirty = false;
    if (!s_logged) {
        ESP_LOGI(TAG, "chunk hash index enabled: buckets=%u, changes=%d",
                 (unsigned)BLOCK_INDEX_BUCKETS, block_changes_count);
        s_logged = true;
    }
}

uint8_t bareiron_block_index_get(short x, uint8_t y, short z)
{
    rebuild_index();

    if (!s_ready) {
        for (int i = 0; i < block_changes_count; ++i) {
            if (!is_real_block_entry(i)) {
                continue;
            }
            if (block_changes[i].x == x && block_changes[i].y == y &&
                block_changes[i].z == z) {
                return block_changes[i].block;
            }
#ifdef ALLOW_CHESTS
            if (block_changes[i].block == B_chest) {
                i += 14;
            }
#endif
        }
        return 0xFFU;
    }

    const int16_t chunk_x = block_to_chunk(x);
    const int16_t chunk_z = block_to_chunk(z);
    int index = s_heads[chunk_hash(chunk_x, chunk_z)];
    while (index >= 0) {
        const BlockChange *change = &block_changes[index];
        if (change->x == x && change->y == y && change->z == z) {
            return change->block;
        }
        index = s_next[index];
    }
    return 0xFFU;
}

void bareiron_block_index_iter_begin(int16_t chunk_x, int16_t chunk_z,
                                     bareiron_block_index_iter_t *iterator)
{
    if (iterator == NULL) {
        return;
    }

    rebuild_index();
    iterator->chunk_x = chunk_x;
    iterator->chunk_z = chunk_z;
    iterator->fallback_cursor = 0;
    iterator->indexed = s_ready;
    iterator->current = s_ready ? s_heads[chunk_hash(chunk_x, chunk_z)] : -1;
}

bool bareiron_block_index_iter_next(bareiron_block_index_iter_t *iterator,
                                    int *block_change_index)
{
    if (iterator == NULL || block_change_index == NULL) {
        return false;
    }

    if (iterator->indexed) {
        while (iterator->current >= 0) {
            const int index = iterator->current;
            iterator->current = s_next[index];
            const BlockChange *change = &block_changes[index];
            if (block_to_chunk(change->x) == iterator->chunk_x &&
                block_to_chunk(change->z) == iterator->chunk_z) {
                *block_change_index = index;
                return true;
            }
        }
        return false;
    }

    while (iterator->fallback_cursor < block_changes_count) {
        const int index = iterator->fallback_cursor++;
        if (!is_real_block_entry(index)) {
            continue;
        }
        const BlockChange *change = &block_changes[index];
#ifdef ALLOW_CHESTS
        if (change->block == B_chest) {
            iterator->fallback_cursor += 14;
        }
#endif
        if (block_to_chunk(change->x) == iterator->chunk_x &&
            block_to_chunk(change->z) == iterator->chunk_z) {
            *block_change_index = index;
            return true;
        }
    }
    return false;
}

void bareiron_block_index_invalidate(short changed_x, short changed_z)
{
    s_dirty = true;
    bareiron_chunk_cache_invalidate_block(changed_x, changed_z);
}

void bareiron_block_index_invalidate_all(void)
{
    s_dirty = true;
    bareiron_chunk_cache_reset();
}
