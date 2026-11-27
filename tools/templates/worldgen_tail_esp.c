uint8_t chunk_section[4096];
ChunkAnchor chunk_anchors[(16 / CHUNK_SIZE + 1) * (16 / CHUNK_SIZE + 1)];
ChunkFeature chunk_features[256 / (CHUNK_SIZE * CHUNK_SIZE)];
uint8_t chunk_section_height[16][16];

static int prepared_chunk_x;
static int prepared_chunk_z;
static uint8_t prepared_chunk_biome;
static uint8_t prepared_chunk_valid;

/*
 * Prepare X/Z-dependent data once for the entire 20-section column.
 * Upstream recomputed this for every Y section, even though anchors,
 * features and the 16x16 height field do not depend on Y.
 */
static uint8_t prepareChunkColumn(int cx, int cz)
{
    if (prepared_chunk_valid && prepared_chunk_x == cx &&
        prepared_chunk_z == cz) {
        return prepared_chunk_biome;
    }

    int anchor_index = 0;
    int feature_index = 0;
    for (int i = cz; i < cz + 16 + CHUNK_SIZE; i += CHUNK_SIZE) {
        for (int j = cx; j < cx + 16 + CHUNK_SIZE; j += CHUNK_SIZE) {
            ChunkAnchor *anchor = chunk_anchors + anchor_index;
            anchor->x = j / CHUNK_SIZE;
            anchor->z = i / CHUNK_SIZE;
            anchor->hash = getChunkHash(anchor->x, anchor->z);
            anchor->biome = getChunkBiome(anchor->x, anchor->z);

            if (i != cz + 16 && j != cx + 16) {
                chunk_features[feature_index] = getFeatureFromAnchor(*anchor);
                ++feature_index;
            }
            ++anchor_index;
        }
    }

    for (int z = 0; z < 16; ++z) {
        for (int x = 0; x < 16; ++x) {
            anchor_index = (x / CHUNK_SIZE) +
                           (z / CHUNK_SIZE) * (16 / CHUNK_SIZE + 1);
            ChunkAnchor *anchor_ptr = chunk_anchors + anchor_index;
            chunk_section_height[x][z] = getHeightAtFromAnchors(
                x % CHUNK_SIZE, z % CHUNK_SIZE, anchor_ptr);
        }
    }

    prepared_chunk_x = cx;
    prepared_chunk_z = cz;
    prepared_chunk_biome = chunk_anchors[0].biome;
    prepared_chunk_valid = true;
    return prepared_chunk_biome;
}

/*
 * Builds one 16x16x16 section into chunk_section.
 *
 * Fast paths:
 *   1. Reuse a section from the PSRAM LRU cache.
 *   2. Reuse the prepared anchors/features/heights for all 20 Y sections.
 *   3. Apply only block changes from this X/Z chunk via a hash index.
 */
uint8_t buildChunkSection(int cx, int cy, int cz)
{
    uint8_t biome;
    if (bareiron_chunk_cache_load(cx, cy, cz, chunk_section, &biome)) {
        return biome;
    }

    biome = prepareChunkColumn(cx, cz);

    for (int j = 0; j < 4096; j += 8) {
        const int y = j / 256 + cy;
        const int rz = j / 16 % 16;
        const int rz_mod = rz % CHUNK_SIZE;
        const int feature_index =
            (j % 16) / CHUNK_SIZE +
            (j / 16 % 16) / CHUNK_SIZE * (16 / CHUNK_SIZE);
        const int anchor_index =
            (j % 16) / CHUNK_SIZE +
            (j / 16 % 16) / CHUNK_SIZE * (16 / CHUNK_SIZE + 1);

        for (int offset = 7; offset >= 0; --offset) {
            const int k = j + offset;
            const int rx = k % 16;
            chunk_section[j + 7 - offset] = getTerrainAtFromCache(
                rx + cx,
                y,
                rz + cz,
                rx % CHUNK_SIZE,
                rz_mod,
                chunk_anchors[anchor_index],
                chunk_features[feature_index],
                chunk_section_height[rx][rz]);
        }
    }

    bareiron_block_index_iter_t iterator;
    bareiron_block_index_iter_begin((int16_t)div_floor(cx, 16),
                                    (int16_t)div_floor(cz, 16),
                                    &iterator);
    int change_index;
    while (bareiron_block_index_iter_next(&iterator, &change_index)) {
        const BlockChange *change = &block_changes[change_index];
        if (change->block == 0xFF || change->block == B_torch) {
            continue;
        }
#ifdef ALLOW_CHESTS
        if (change->block == B_chest) {
            continue;
        }
#endif
        if (change->y < cy || change->y >= cy + 16) {
            continue;
        }
        if (change->x < cx || change->x >= cx + 16 ||
            change->z < cz || change->z >= cz + 16) {
            continue;
        }

        const int dx = change->x - cx;
        const int dy = change->y - cy;
        const int dz = change->z - cz;
        const unsigned address =
            (unsigned)(dx + (dz << 4) + (dy << 8));
        const unsigned index =
            (address & ~7U) | (7U - (address & 7U));
        chunk_section[index] = change->block;
    }

    bareiron_chunk_cache_store(cx, cy, cz, chunk_section, biome);
    return biome;
}
