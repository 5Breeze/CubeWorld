#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * PSRAM-backed cache for the 20 generated 16x16x16 sections in a chunk.
 * cx/cz are block-space chunk origins (multiples of 16); cy is section Y.
 */
bool bareiron_chunk_cache_load(int cx, int cy, int cz,
                               uint8_t *section_out,
                               uint8_t *biome_out);
void bareiron_chunk_cache_store(int cx, int cy, int cz,
                                const uint8_t *section,
                                uint8_t biome);
void bareiron_chunk_cache_invalidate_block(short x, short z);
void bareiron_chunk_cache_reset(void);
void bareiron_chunk_cache_get_stats(uint32_t *hits, uint32_t *misses,
                                    unsigned *allocated_entries);
