#include "bareiron_recent_chunks.h"

#include <stddef.h>

#define EMPTY_CHUNK_COORD ((short)32767)

typedef struct {
    int owner_fd;
    uint8_t cursor;
    short x[BAREIRON_RECENT_CHUNK_HISTORY];
    short z[BAREIRON_RECENT_CHUNK_HISTORY];
} recent_chunk_state_t;

static recent_chunk_state_t s_states[MAX_PLAYERS];

static recent_chunk_state_t *state_for_player(PlayerData *player)
{
    if (player == NULL) {
        return NULL;
    }
    const ptrdiff_t index = player - player_data;
    if (index < 0 || index >= MAX_PLAYERS) {
        return NULL;
    }
    return &s_states[index];
}

void bareiron_recent_chunks_reset(PlayerData *player)
{
    recent_chunk_state_t *state = state_for_player(player);
    if (state == NULL) {
        return;
    }

    state->owner_fd = player->client_fd;
    state->cursor = 0U;
    for (unsigned i = 0; i < BAREIRON_RECENT_CHUNK_HISTORY; ++i) {
        state->x[i] = EMPTY_CHUNK_COORD;
        state->z[i] = EMPTY_CHUNK_COORD;
    }
}

bool bareiron_recent_chunks_seen_or_add(PlayerData *player,
                                        short chunk_x, short chunk_z)
{
    recent_chunk_state_t *state = state_for_player(player);
    if (state == NULL) {
        return false;
    }
    if (state->owner_fd != player->client_fd) {
        bareiron_recent_chunks_reset(player);
    }

    for (unsigned i = 0; i < BAREIRON_RECENT_CHUNK_HISTORY; ++i) {
        if (state->x[i] == chunk_x && state->z[i] == chunk_z) {
            return true;
        }
    }

    state->x[state->cursor] = chunk_x;
    state->z[state->cursor] = chunk_z;
    state->cursor = (uint8_t)((state->cursor + 1U) %
                              BAREIRON_RECENT_CHUNK_HISTORY);
    return false;
}
