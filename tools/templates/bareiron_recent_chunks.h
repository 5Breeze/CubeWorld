#pragma once

#include <stdbool.h>

#include "globals.h"

#define BAREIRON_RECENT_CHUNK_HISTORY 64U

void bareiron_recent_chunks_reset(PlayerData *player);
bool bareiron_recent_chunks_seen_or_add(PlayerData *player,
                                        short chunk_x, short chunk_z);
