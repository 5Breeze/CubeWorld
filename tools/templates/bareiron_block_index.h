#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int16_t chunk_x;
    int16_t chunk_z;
    int current;
    int fallback_cursor;
    bool indexed;
} bareiron_block_index_iter_t;

uint8_t bareiron_block_index_get(short x, uint8_t y, short z);
void bareiron_block_index_iter_begin(int16_t chunk_x, int16_t chunk_z,
                                     bareiron_block_index_iter_t *iterator);
bool bareiron_block_index_iter_next(bareiron_block_index_iter_t *iterator,
                                    int *block_change_index);
void bareiron_block_index_invalidate(short changed_x, short changed_z);
void bareiron_block_index_invalidate_all(void);
