#include "bareiron_chunk_cache.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "globals.h"

#ifndef BAREIRON_CHUNK_CACHE_ENTRIES
#define BAREIRON_CHUNK_CACHE_ENTRIES 16U
#endif

#define CHUNK_SECTION_BYTES 4096U
#define CHUNK_SECTION_COUNT 20U
#define CHUNK_ENTRY_BYTES (CHUNK_SECTION_BYTES * CHUNK_SECTION_COUNT)
#define CHUNK_ALL_SECTIONS_MASK ((1U << CHUNK_SECTION_COUNT) - 1U)

typedef struct {
    uint8_t *sections;
    int16_t chunk_x;
    int16_t chunk_z;
    uint8_t biome;
    uint8_t valid;
    uint32_t world_seed_key;
    uint32_t valid_sections;
    uint32_t lru_stamp;
} chunk_cache_entry_t;

static const char *TAG = "chunk_cache";
static chunk_cache_entry_t s_entries[BAREIRON_CHUNK_CACHE_ENTRIES];
static uint32_t s_stamp;
static uint32_t s_hits;
static uint32_t s_misses;
static unsigned s_allocated_entries;
static bool s_logged_ready;

static int16_t block_to_chunk(short coordinate)
{
    int value = coordinate;
    int chunk = value / 16;
    if (value < 0 && (value % 16) != 0) {
        --chunk;
    }
    return (int16_t)chunk;
}

static bool section_index_from_y(int cy, unsigned *section_index)
{
    if (cy < 0 || cy >= (int)(CHUNK_SECTION_COUNT * 16U) ||
        (cy & 15) != 0) {
        return false;
    }
    *section_index = (unsigned)cy >> 4;
    return true;
}

static chunk_cache_entry_t *find_entry(int16_t chunk_x, int16_t chunk_z)
{
    for (unsigned i = 0; i < BAREIRON_CHUNK_CACHE_ENTRIES; ++i) {
        chunk_cache_entry_t *entry = &s_entries[i];
        if (!entry->valid) {
            continue;
        }
        if (entry->world_seed_key == world_seed &&
            entry->chunk_x == chunk_x && entry->chunk_z == chunk_z) {
            entry->lru_stamp = ++s_stamp;
            return entry;
        }
    }
    return NULL;
}

static chunk_cache_entry_t *select_entry(int16_t chunk_x, int16_t chunk_z)
{
    chunk_cache_entry_t *selected = NULL;

    for (unsigned i = 0; i < BAREIRON_CHUNK_CACHE_ENTRIES; ++i) {
        chunk_cache_entry_t *entry = &s_entries[i];
        if (!entry->valid) {
            selected = entry;
            if (entry->sections != NULL) {
                break;
            }
        } else if (selected == NULL ||
                   (selected->valid && entry->lru_stamp < selected->lru_stamp)) {
            selected = entry;
        }
    }

    if (selected == NULL) {
        return NULL;
    }

    if (selected->sections == NULL) {
        selected->sections = heap_caps_malloc(
            CHUNK_ENTRY_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (selected->sections == NULL) {
            return NULL;
        }
        ++s_allocated_entries;
        if (!s_logged_ready) {
            ESP_LOGI(TAG,
                     "PSRAM section cache enabled: entries=%u, bytes/entry=%u",
                     (unsigned)BAREIRON_CHUNK_CACHE_ENTRIES,
                     (unsigned)CHUNK_ENTRY_BYTES);
            s_logged_ready = true;
        }
    }

    selected->chunk_x = chunk_x;
    selected->chunk_z = chunk_z;
    selected->world_seed_key = world_seed;
    selected->valid_sections = 0U;
    selected->biome = 0U;
    selected->valid = 1U;
    selected->lru_stamp = ++s_stamp;
    return selected;
}

bool bareiron_chunk_cache_load(int cx, int cy, int cz,
                               uint8_t *section_out,
                               uint8_t *biome_out)
{
    unsigned section_index;
    if (section_out == NULL || biome_out == NULL ||
        !section_index_from_y(cy, &section_index)) {
        ++s_misses;
        return false;
    }

    const int16_t chunk_x = (int16_t)(cx / 16);
    const int16_t chunk_z = (int16_t)(cz / 16);
    chunk_cache_entry_t *entry = find_entry(chunk_x, chunk_z);
    if (entry == NULL ||
        (entry->valid_sections & (1U << section_index)) == 0U) {
        ++s_misses;
        return false;
    }

    memcpy(section_out,
           entry->sections + section_index * CHUNK_SECTION_BYTES,
           CHUNK_SECTION_BYTES);
    *biome_out = entry->biome;
    ++s_hits;
    return true;
}

void bareiron_chunk_cache_store(int cx, int cy, int cz,
                                const uint8_t *section,
                                uint8_t biome)
{
    unsigned section_index;
    if (section == NULL || !section_index_from_y(cy, &section_index)) {
        return;
    }

    const int16_t chunk_x = (int16_t)(cx / 16);
    const int16_t chunk_z = (int16_t)(cz / 16);
    chunk_cache_entry_t *entry = find_entry(chunk_x, chunk_z);
    if (entry == NULL) {
        entry = select_entry(chunk_x, chunk_z);
    }
    if (entry == NULL) {
        return;
    }

    memcpy(entry->sections + section_index * CHUNK_SECTION_BYTES,
           section, CHUNK_SECTION_BYTES);
    entry->biome = biome;
    entry->valid_sections |= 1U << section_index;
    entry->lru_stamp = ++s_stamp;

    if (entry->valid_sections == CHUNK_ALL_SECTIONS_MASK) {
        /* A complete column is now reusable without world generation. */
        entry->valid = 1U;
    }
}

void bareiron_chunk_cache_invalidate_block(short x, short z)
{
    const int16_t chunk_x = block_to_chunk(x);
    const int16_t chunk_z = block_to_chunk(z);

    for (unsigned i = 0; i < BAREIRON_CHUNK_CACHE_ENTRIES; ++i) {
        chunk_cache_entry_t *entry = &s_entries[i];
        if (entry->valid && entry->chunk_x == chunk_x &&
            entry->chunk_z == chunk_z) {
            entry->valid = 0U;
            entry->valid_sections = 0U;
        }
    }
}

void bareiron_chunk_cache_reset(void)
{
    for (unsigned i = 0; i < BAREIRON_CHUNK_CACHE_ENTRIES; ++i) {
        s_entries[i].valid = 0U;
        s_entries[i].valid_sections = 0U;
    }
    s_hits = 0U;
    s_misses = 0U;
}

void bareiron_chunk_cache_get_stats(uint32_t *hits, uint32_t *misses,
                                    unsigned *allocated_entries)
{
    if (hits != NULL) {
        *hits = s_hits;
    }
    if (misses != NULL) {
        *misses = s_misses;
    }
    if (allocated_entries != NULL) {
        *allocated_entries = s_allocated_entries;
    }
}
