#define _POSIX_C_SOURCE 200809L

#include "bareiron_storage.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "tools.h"

#ifndef BAREIRON_STORAGE_DIRECTORY
#define BAREIRON_STORAGE_DIRECTORY "/world"
#endif

#define BASE_PATH        BAREIRON_STORAGE_DIRECTORY "/world.bin"
#define BASE_NEW_PATH    BAREIRON_STORAGE_DIRECTORY "/world.bin.new"
#define BASE_BACKUP_PATH BAREIRON_STORAGE_DIRECTORY "/world.bin.bak"
#define JOURNAL_PATH     BAREIRON_STORAGE_DIRECTORY "/world.log"

#define JOURNAL_VERSION 1U
#define JOURNAL_HEADER_SIZE 32U
#define PATCH_HEADER_SIZE 8U
#define JOURNAL_COMPACT_BYTES (256U * 1024U)
#define JOURNAL_COMPACT_INTERVAL_US (30LL * 60LL * 1000000LL)
#define JOURNAL_FSYNC_INTERVAL_US (60LL * 1000000LL)
#define JOURNAL_FSYNC_BATCHES 4U

#define LOGICAL_BLOCK_BYTES  (sizeof(block_changes))
#define LOGICAL_PLAYER_BYTES (sizeof(player_data))
#define LOGICAL_TOTAL_BYTES  (LOGICAL_BLOCK_BYTES + LOGICAL_PLAYER_BYTES)

static const char *TAG = "world_store";
static const uint8_t JOURNAL_MAGIC[8] = {
    'B', 'R', 'J', 'N', 'L', '0', '1', '\0'
};

#pragma pack(push, 1)
typedef struct {
    uint8_t magic[8];
    uint32_t version;
    uint32_t sequence;
    uint16_t used_bytes;
    uint16_t record_count;
    uint32_t flags;
    uint32_t crc32;
    uint32_t reserved;
} journal_page_header_t;

typedef struct {
    uint8_t type;
    uint8_t flags;
    uint16_t length;
    uint32_t offset;
} journal_patch_header_t;
#pragma pack(pop)

_Static_assert(sizeof(journal_page_header_t) == JOURNAL_HEADER_SIZE,
               "journal page header must be 32 bytes");
_Static_assert(sizeof(journal_patch_header_t) == PATCH_HEADER_SIZE,
               "journal patch header must be 8 bytes");
_Static_assert(BAREIRON_STORAGE_PAGE_SIZE == 2048U,
               "journal writes must match the 2 KiB NAND page size");

static uint8_t *s_shadow_blocks;
static uint8_t *s_shadow_players;
static FILE *s_journal_file;
static uint8_t *s_journal_stdio_buffer;
static uint32_t s_next_sequence;
static size_t s_journal_bytes;
static unsigned s_unsynced_batches;
static int64_t s_last_fsync_us;
static int64_t s_last_compact_us;
static int64_t s_last_interval_us;
static bool s_initialized;
static bool s_dirty_hint = true;

typedef struct {
    uint8_t *data;
    size_t size;
    bool internal_dma;
} storage_io_buffer_t;

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t length)
{
    while (length-- > 0U) {
        crc ^= *data++;
        for (unsigned bit = 0; bit < 8U; ++bit) {
            const uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return crc;
}

static uint32_t crc32_buffer(const void *data, size_t length)
{
    return crc32_update(0xFFFFFFFFU, (const uint8_t *)data, length) ^
           0xFFFFFFFFU;
}

static void *storage_alloc(size_t size)
{
    void *memory = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (memory == NULL) {
        memory = malloc(size);
    }
    return memory;
}

static void *storage_internal_dma_alloc(size_t size)
{
    return heap_caps_malloc(size,
                            MALLOC_CAP_DMA |
                                MALLOC_CAP_INTERNAL |
                                MALLOC_CAP_8BIT);
}

static storage_io_buffer_t storage_io_buffer_alloc(size_t preferred)
{
    storage_io_buffer_t buffer = {0};
    static const size_t dma_candidates[] = {
        32U * 1024U,
        16U * 1024U,
        8U * 1024U,
        2U * 1024U,
    };

    for (size_t index = 0;
         index < sizeof(dma_candidates) / sizeof(dma_candidates[0]);
         ++index) {
        const size_t candidate = dma_candidates[index];
        if (candidate > preferred) {
            continue;
        }
        buffer.data = storage_internal_dma_alloc(candidate);
        if (buffer.data != NULL) {
            buffer.size = candidate;
            buffer.internal_dma = true;
            return buffer;
        }
    }

    buffer.data = storage_alloc(preferred);
    if (buffer.data != NULL) {
        buffer.size = preferred;
        buffer.internal_dma = false;
        return buffer;
    }

    if (preferred > 8U * 1024U) {
        buffer.data = storage_alloc(8U * 1024U);
        if (buffer.data != NULL) {
            buffer.size = 8U * 1024U;
        }
    }
    return buffer;
}

static void storage_io_buffer_free(storage_io_buffer_t *buffer)
{
    if (buffer == NULL) {
        return;
    }
    free(buffer->data);
    memset(buffer, 0, sizeof(*buffer));
}

static uint8_t *storage_stdio_buffer_alloc(void)
{
    return storage_alloc(BAREIRON_STORAGE_IO_BUFFER_SIZE);
}

static esp_err_t sync_file(FILE *file)
{
    if (file == NULL || fflush(file) != 0) {
        return ESP_FAIL;
    }
    const int descriptor = fileno(file);
    if (descriptor >= 0 && fsync(descriptor) != 0) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

static bool file_has_size(const char *path, size_t expected)
{
    struct stat information;
    return stat(path, &information) == 0 &&
           information.st_size == (off_t)expected;
}

static esp_err_t recover_atomic_base(void)
{
    if (file_has_size(BASE_PATH, LOGICAL_TOTAL_BYTES)) {
        (void)remove(BASE_NEW_PATH);
        return ESP_OK;
    }

    struct stat base_information;
    const bool base_exists = stat(BASE_PATH, &base_information) == 0;
    if (base_exists) {
        /* Preserve an unexpected file for diagnosis; never overwrite it. */
        return ESP_ERR_INVALID_SIZE;
    }

    if (file_has_size(BASE_NEW_PATH, LOGICAL_TOTAL_BYTES)) {
        if (rename(BASE_NEW_PATH, BASE_PATH) == 0) {
            ESP_LOGW(TAG, "recovered interrupted world.bin replacement from .new");
            return ESP_OK;
        }
        return ESP_FAIL;
    }
    if (file_has_size(BASE_BACKUP_PATH, LOGICAL_TOTAL_BYTES)) {
        if (rename(BASE_BACKUP_PATH, BASE_PATH) == 0) {
            ESP_LOGW(TAG, "recovered interrupted world.bin replacement from .bak");
            return ESP_OK;
        }
        return ESP_FAIL;
    }
    return ESP_ERR_NOT_FOUND;
}

static esp_err_t read_exact_buffered(FILE *file, void *destination,
                                     size_t length)
{
    storage_io_buffer_t buffer =
        storage_io_buffer_alloc(BAREIRON_STORAGE_IO_BUFFER_SIZE);
    if (buffer.data == NULL) {
        return ESP_ERR_NO_MEM;
    }

    uint8_t *output = destination;
    size_t remaining = length;
    esp_err_t err = ESP_OK;
    while (remaining > 0U) {
        const size_t chunk = remaining < buffer.size ? remaining : buffer.size;
        if (fread(buffer.data, 1, chunk, file) != chunk) {
            err = ESP_FAIL;
            break;
        }
        memcpy(output, buffer.data, chunk);
        output += chunk;
        remaining -= chunk;
    }
    storage_io_buffer_free(&buffer);
    return err;
}

static esp_err_t write_exact_buffered(FILE *file, const void *source,
                                      size_t length)
{
    storage_io_buffer_t buffer =
        storage_io_buffer_alloc(BAREIRON_STORAGE_IO_BUFFER_SIZE);
    if (buffer.data == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const uint8_t *input = source;
    size_t remaining = length;
    esp_err_t err = ESP_OK;
    while (remaining > 0U) {
        const size_t chunk = remaining < buffer.size ? remaining : buffer.size;
        memcpy(buffer.data, input, chunk);
        if (fwrite(buffer.data, 1, chunk, file) != chunk) {
            err = ESP_FAIL;
            break;
        }
        input += chunk;
        remaining -= chunk;
    }
    storage_io_buffer_free(&buffer);
    return err;
}

static void sanitize_players(PlayerData *players)
{
    for (size_t index = 0; index < MAX_PLAYERS; ++index) {
        PlayerData *player = &players[index];
        const uint8_t old_flags = player->flags;
        player->client_fd = -1;
#ifdef SCALE_MOVEMENT_UPDATES_TO_PLAYER_COUNT
        player->packets_since_update = 0;
#endif
        player->flagval_16 = 0;
        player->flagval_8 = 0;
        player->flags = 0;
        if ((old_flags & 0x80U) != 0U) {
            memset(player->craft_items, 0, sizeof(player->craft_items));
            memset(player->craft_count, 0, sizeof(player->craft_count));
        }
    }
}

static void initialize_blank_blocks(BlockChange *blocks)
{
    memset(blocks, 0, LOGICAL_BLOCK_BYTES);
    for (size_t index = 0; index < MAX_BLOCK_CHANGES; ++index) {
        blocks[index].block = 0xFFU;
    }
}

static void initialize_blank_players(PlayerData *players)
{
    memset(players, 0, LOGICAL_PLAYER_BYTES);
    sanitize_players(players);
}

static esp_err_t read_base_snapshot(BlockChange *blocks, PlayerData *players,
                                    bool allow_missing)
{
    const esp_err_t recovery = recover_atomic_base();
    if (recovery != ESP_OK && recovery != ESP_ERR_NOT_FOUND) {
        return recovery;
    }

    struct stat information;
    if (stat(BASE_PATH, &information) != 0) {
        if (allow_missing && errno == ENOENT) {
            initialize_blank_blocks(blocks);
            initialize_blank_players(players);
            return ESP_ERR_NOT_FOUND;
        }
        return ESP_FAIL;
    }
    if (information.st_size != (off_t)LOGICAL_TOTAL_BYTES) {
        ESP_LOGE(TAG, "invalid world.bin size: %ld, expected %u",
                 (long)information.st_size, (unsigned)LOGICAL_TOTAL_BYTES);
        return ESP_ERR_INVALID_SIZE;
    }

    FILE *file = fopen(BASE_PATH, "rb");
    if (file == NULL) {
        return ESP_FAIL;
    }
    uint8_t *stdio_buffer = storage_stdio_buffer_alloc();
    if (stdio_buffer != NULL) {
        (void)setvbuf(file, (char *)stdio_buffer, _IOFBF,
                      BAREIRON_STORAGE_IO_BUFFER_SIZE);
    }

    esp_err_t err = read_exact_buffered(file, blocks, LOGICAL_BLOCK_BYTES);
    if (err == ESP_OK) {
        err = read_exact_buffered(file, players, LOGICAL_PLAYER_BYTES);
    }
    fclose(file);
    free(stdio_buffer);
    if (err == ESP_OK) {
        sanitize_players(players);
    }
    return err;
}

static uint32_t page_crc(uint8_t page[BAREIRON_STORAGE_PAGE_SIZE])
{
    journal_page_header_t *header = (journal_page_header_t *)page;
    const uint32_t stored = header->crc32;
    header->crc32 = 0U;
    const uint32_t result = crc32_buffer(page, BAREIRON_STORAGE_PAGE_SIZE);
    header->crc32 = stored;
    return result;
}

static esp_err_t apply_logical_patch(BlockChange *blocks, PlayerData *players,
                                     uint32_t offset, const uint8_t *data,
                                     size_t length)
{
    if (offset > LOGICAL_TOTAL_BYTES ||
        length > LOGICAL_TOTAL_BYTES - offset) {
        return ESP_ERR_INVALID_SIZE;
    }

    size_t remaining = length;
    uint32_t cursor = offset;
    const uint8_t *source = data;
    if (cursor < LOGICAL_BLOCK_BYTES) {
        size_t block_bytes = LOGICAL_BLOCK_BYTES - cursor;
        if (block_bytes > remaining) {
            block_bytes = remaining;
        }
        memcpy((uint8_t *)blocks + cursor, source, block_bytes);
        cursor += (uint32_t)block_bytes;
        source += block_bytes;
        remaining -= block_bytes;
    }
    if (remaining > 0U) {
        const uint32_t player_offset =
            cursor - (uint32_t)LOGICAL_BLOCK_BYTES;
        memcpy((uint8_t *)players + player_offset, source, remaining);
    }
    return ESP_OK;
}

static esp_err_t replay_journal(BlockChange *blocks, PlayerData *players,
                                bool repair_tail, uint32_t *next_sequence,
                                size_t *valid_bytes)
{
    FILE *file = fopen(JOURNAL_PATH, "rb");
    if (file == NULL) {
        if (errno == ENOENT) {
            if (next_sequence != NULL) {
                *next_sequence = 1U;
            }
            if (valid_bytes != NULL) {
                *valid_bytes = 0U;
            }
            return ESP_OK;
        }
        return ESP_FAIL;
    }

    storage_io_buffer_t page_buffer =
        storage_io_buffer_alloc(BAREIRON_STORAGE_PAGE_SIZE);
    if (page_buffer.data == NULL ||
        page_buffer.size < BAREIRON_STORAGE_PAGE_SIZE) {
        storage_io_buffer_free(&page_buffer);
        fclose(file);
        return ESP_ERR_NO_MEM;
    }
    uint8_t *page = page_buffer.data;

    uint32_t expected_sequence = 1U;
    size_t accepted_bytes = 0U;
    bool invalid_tail = false;

    for (;;) {
        const size_t read = fread(page, 1, BAREIRON_STORAGE_PAGE_SIZE, file);
        if (read == 0U) {
            break;
        }
        if (read != BAREIRON_STORAGE_PAGE_SIZE) {
            invalid_tail = true;
            break;
        }

        journal_page_header_t *header = (journal_page_header_t *)page;
        const uint32_t stored_crc = header->crc32;
        if (memcmp(header->magic, JOURNAL_MAGIC, sizeof(JOURNAL_MAGIC)) != 0 ||
            header->version != JOURNAL_VERSION ||
            header->used_bytes >
                BAREIRON_STORAGE_PAGE_SIZE - JOURNAL_HEADER_SIZE ||
            header->sequence != expected_sequence ||
            page_crc(page) != stored_crc) {
            invalid_tail = true;
            break;
        }

        size_t cursor = JOURNAL_HEADER_SIZE;
        const size_t end = JOURNAL_HEADER_SIZE + header->used_bytes;
        uint16_t records = 0U;

        /* Validate the whole page before applying any patch from it. */
        while (cursor < end) {
            if (end - cursor < PATCH_HEADER_SIZE) {
                invalid_tail = true;
                break;
            }
            const journal_patch_header_t *patch =
                (const journal_patch_header_t *)(page + cursor);
            cursor += PATCH_HEADER_SIZE;
            if (patch->type != 1U || patch->length == 0U ||
                patch->offset > LOGICAL_TOTAL_BYTES ||
                patch->length > LOGICAL_TOTAL_BYTES - patch->offset ||
                patch->length > end - cursor) {
                invalid_tail = true;
                break;
            }
            cursor += patch->length;
            ++records;
        }
        if (invalid_tail || cursor != end || records != header->record_count) {
            invalid_tail = true;
            break;
        }

        cursor = JOURNAL_HEADER_SIZE;
        while (cursor < end) {
            const journal_patch_header_t *patch =
                (const journal_patch_header_t *)(page + cursor);
            cursor += PATCH_HEADER_SIZE;
            if (apply_logical_patch(blocks, players, patch->offset,
                                    page + cursor, patch->length) != ESP_OK) {
                invalid_tail = true;
                break;
            }
            cursor += patch->length;
        }
        if (invalid_tail) {
            break;
        }

        accepted_bytes += BAREIRON_STORAGE_PAGE_SIZE;
        ++expected_sequence;
    }

    fclose(file);
    storage_io_buffer_free(&page_buffer);
    sanitize_players(players);

    if (next_sequence != NULL) {
        *next_sequence = expected_sequence;
    }
    if (valid_bytes != NULL) {
        *valid_bytes = accepted_bytes;
    }

    if (invalid_tail) {
        ESP_LOGW(TAG,
                 "ignoring incomplete or invalid journal tail after %u bytes",
                 (unsigned)accepted_bytes);
        if (repair_tail) {
            FILE *repair = fopen(JOURNAL_PATH, "r+b");
            if (repair != NULL) {
                const int descriptor = fileno(repair);
                if (descriptor >= 0 &&
                    ftruncate(descriptor, (off_t)accepted_bytes) == 0) {
                    (void)sync_file(repair);
                }
                fclose(repair);
            }
        }
    }
    return ESP_OK;
}

static esp_err_t write_base_atomic(const BlockChange *blocks,
                                   const PlayerData *players)
{
    PlayerData *safe_players = storage_alloc(LOGICAL_PLAYER_BYTES);
    if (safe_players == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(safe_players, players, LOGICAL_PLAYER_BYTES);
    sanitize_players(safe_players);

    (void)remove(BASE_NEW_PATH);
    FILE *file = fopen(BASE_NEW_PATH, "wb");
    if (file == NULL) {
        free(safe_players);
        return ESP_FAIL;
    }

    uint8_t *stdio_buffer = storage_stdio_buffer_alloc();
    if (stdio_buffer != NULL) {
        (void)setvbuf(file, (char *)stdio_buffer, _IOFBF,
                      BAREIRON_STORAGE_IO_BUFFER_SIZE);
    }

    esp_err_t err = write_exact_buffered(file, blocks, LOGICAL_BLOCK_BYTES);
    if (err == ESP_OK) {
        err = write_exact_buffered(file, safe_players, LOGICAL_PLAYER_BYTES);
    }
    if (err == ESP_OK) {
        err = sync_file(file);
    }
    fclose(file);
    free(stdio_buffer);
    free(safe_players);

    if (err != ESP_OK) {
        (void)remove(BASE_NEW_PATH);
        return err;
    }

    (void)remove(BASE_BACKUP_PATH);
    struct stat information;
    const bool base_exists = stat(BASE_PATH, &information) == 0;
    if (base_exists && rename(BASE_PATH, BASE_BACKUP_PATH) != 0) {
        (void)remove(BASE_NEW_PATH);
        return ESP_FAIL;
    }
    if (rename(BASE_NEW_PATH, BASE_PATH) != 0) {
        if (base_exists) {
            (void)rename(BASE_BACKUP_PATH, BASE_PATH);
        }
        (void)remove(BASE_NEW_PATH);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static void close_journal(void)
{
    if (s_journal_file != NULL) {
        (void)fflush(s_journal_file);
        fclose(s_journal_file);
        s_journal_file = NULL;
    }
    free(s_journal_stdio_buffer);
    s_journal_stdio_buffer = NULL;
}

static esp_err_t open_journal(void)
{
    if (s_journal_file != NULL) {
        return ESP_OK;
    }
    s_journal_file = fopen(JOURNAL_PATH, "ab+");
    if (s_journal_file == NULL) {
        return ESP_FAIL;
    }
    s_journal_stdio_buffer = storage_stdio_buffer_alloc();
    if (s_journal_stdio_buffer != NULL) {
        (void)setvbuf(s_journal_file, (char *)s_journal_stdio_buffer,
                      _IOFBF, BAREIRON_STORAGE_IO_BUFFER_SIZE);
    }
    return ESP_OK;
}

typedef struct {
    uint8_t *page;
    size_t used;
    uint16_t record_count;
    unsigned pages_written;
} journal_builder_t;

static void builder_reset(journal_builder_t *builder)
{
    memset(builder->page, 0xFF, BAREIRON_STORAGE_PAGE_SIZE);
    journal_page_header_t *header =
        (journal_page_header_t *)builder->page;
    memcpy(header->magic, JOURNAL_MAGIC, sizeof(JOURNAL_MAGIC));
    header->version = JOURNAL_VERSION;
    header->sequence = s_next_sequence;
    header->used_bytes = 0U;
    header->record_count = 0U;
    header->flags = 0U;
    header->crc32 = 0U;
    header->reserved = 0U;
    builder->used = 0U;
    builder->record_count = 0U;
}

static esp_err_t builder_flush_page(journal_builder_t *builder)
{
    if (builder->record_count == 0U) {
        return ESP_OK;
    }
    journal_page_header_t *header =
        (journal_page_header_t *)builder->page;
    header->sequence = s_next_sequence;
    header->used_bytes = (uint16_t)builder->used;
    header->record_count = builder->record_count;
    header->crc32 = 0U;
    header->crc32 = crc32_buffer(builder->page,
                                 BAREIRON_STORAGE_PAGE_SIZE);

    if (fwrite(builder->page, 1, BAREIRON_STORAGE_PAGE_SIZE,
               s_journal_file) != BAREIRON_STORAGE_PAGE_SIZE) {
        return ESP_FAIL;
    }
    ++s_next_sequence;
    s_journal_bytes += BAREIRON_STORAGE_PAGE_SIZE;
    ++builder->pages_written;
    builder_reset(builder);
    return ESP_OK;
}

static esp_err_t builder_add_patch(journal_builder_t *builder,
                                   uint32_t offset,
                                   const uint8_t *data,
                                   size_t length)
{
    while (length > 0U) {
        size_t available = BAREIRON_STORAGE_PAGE_SIZE -
                           JOURNAL_HEADER_SIZE - builder->used;
        if (available <= PATCH_HEADER_SIZE) {
            const esp_err_t flush_err = builder_flush_page(builder);
            if (flush_err != ESP_OK) {
                return flush_err;
            }
            available = BAREIRON_STORAGE_PAGE_SIZE - JOURNAL_HEADER_SIZE;
        }

        size_t chunk = available - PATCH_HEADER_SIZE;
        if (chunk > UINT16_MAX) {
            chunk = UINT16_MAX;
        }
        if (chunk > length) {
            chunk = length;
        }

        const size_t cursor = JOURNAL_HEADER_SIZE + builder->used;
        journal_patch_header_t *patch =
            (journal_patch_header_t *)(builder->page + cursor);
        patch->type = 1U;
        patch->flags = 0U;
        patch->length = (uint16_t)chunk;
        patch->offset = offset;
        memcpy(builder->page + cursor + PATCH_HEADER_SIZE, data, chunk);

        builder->used += PATCH_HEADER_SIZE + chunk;
        ++builder->record_count;
        offset += (uint32_t)chunk;
        data += chunk;
        length -= chunk;
    }
    return ESP_OK;
}

static esp_err_t append_changed_records(const uint8_t *current,
                                        const uint8_t *shadow,
                                        size_t record_size,
                                        size_t record_count,
                                        uint32_t logical_offset,
                                        journal_builder_t *builder,
                                        bool *changed)
{
    size_t index = 0U;
    while (index < record_count) {
        if (memcmp(current + index * record_size,
                   shadow + index * record_size,
                   record_size) == 0) {
            ++index;
            continue;
        }

        const size_t start = index;
        do {
            ++index;
        } while (index < record_count &&
                 memcmp(current + index * record_size,
                        shadow + index * record_size,
                        record_size) != 0);

        const size_t bytes = (index - start) * record_size;
        const esp_err_t err = builder_add_patch(
            builder,
            logical_offset + (uint32_t)(start * record_size),
            current + start * record_size,
            bytes);
        if (err != ESP_OK) {
            return err;
        }
        *changed = true;
    }
    return ESP_OK;
}

static esp_err_t maybe_sync_journal(bool force_sync)
{
    if (s_journal_file == NULL || s_unsynced_batches == 0U) {
        return ESP_OK;
    }
    const int64_t now = esp_timer_get_time();
    if (!force_sync &&
        s_unsynced_batches < JOURNAL_FSYNC_BATCHES &&
        now - s_last_fsync_us < JOURNAL_FSYNC_INTERVAL_US) {
        return ESP_OK;
    }

    const esp_err_t err = sync_file(s_journal_file);
    if (err == ESP_OK) {
        s_unsynced_batches = 0U;
        s_last_fsync_us = now;
    }
    return err;
}

static void release_runtime_state(void)
{
    close_journal();
    free(s_shadow_blocks);
    free(s_shadow_players);
    s_shadow_blocks = NULL;
    s_shadow_players = NULL;
    s_next_sequence = 1U;
    s_journal_bytes = 0U;
    s_unsynced_batches = 0U;
    s_last_fsync_us = 0;
    s_last_compact_us = 0;
    s_last_interval_us = 0;
    s_initialized = false;
    s_dirty_hint = true;
}

esp_err_t bareiron_storage_flush(bool force_sync)
{
    if (!s_initialized || s_shadow_blocks == NULL ||
        s_shadow_players == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    PlayerData *safe_players = storage_alloc(LOGICAL_PLAYER_BYTES);
    storage_io_buffer_t page_buffer =
        storage_io_buffer_alloc(BAREIRON_STORAGE_PAGE_SIZE);
    if (safe_players == NULL || page_buffer.data == NULL ||
        page_buffer.size < BAREIRON_STORAGE_PAGE_SIZE) {
        free(safe_players);
        storage_io_buffer_free(&page_buffer);
        return ESP_ERR_NO_MEM;
    }
    memcpy(safe_players, player_data, LOGICAL_PLAYER_BYTES);
    sanitize_players(safe_players);

    journal_builder_t builder = {
        .page = page_buffer.data,
        .used = 0U,
        .record_count = 0U,
        .pages_written = 0U,
    };
    builder_reset(&builder);

    /*
     * The explicit hint is consumed here, but both arrays are still scanned.
     * A few upstream player paths mutate data without immediately calling the
     * serializer; scanning roughly 124 KiB once per interval is safer than
     * losing those updates.
     */
    const bool had_dirty_hint = s_dirty_hint;
    (void)had_dirty_hint;
    s_dirty_hint = false;

    bool changed = false;
    esp_err_t err = append_changed_records(
        (const uint8_t *)block_changes,
        s_shadow_blocks,
        sizeof(BlockChange),
        MAX_BLOCK_CHANGES,
        0U,
        &builder,
        &changed);
    if (err == ESP_OK) {
        err = append_changed_records(
            (const uint8_t *)safe_players,
            s_shadow_players,
            sizeof(PlayerData),
            MAX_PLAYERS,
            (uint32_t)LOGICAL_BLOCK_BYTES,
            &builder,
            &changed);
    }

    if (err == ESP_OK && changed) {
        err = open_journal();
    }
    if (err == ESP_OK && changed) {
        err = builder_flush_page(&builder);
    }
    if (err == ESP_OK && changed) {
        if (fflush(s_journal_file) != 0) {
            err = ESP_FAIL;
        } else {
            ++s_unsynced_batches;
            memcpy(s_shadow_blocks, block_changes, LOGICAL_BLOCK_BYTES);
            memcpy(s_shadow_players, safe_players, LOGICAL_PLAYER_BYTES);
            ESP_LOGD(TAG,
                     "journal append: %u aligned page(s), total=%u bytes%s",
                     builder.pages_written,
                     (unsigned)s_journal_bytes,
                     had_dirty_hint ? "" : " (detected by scan)");
        }
    }

    if (err != ESP_OK) {
        s_dirty_hint = true;
    }
    free(safe_players);
    storage_io_buffer_free(&page_buffer);
    if (err != ESP_OK) {
        return err;
    }

    err = maybe_sync_journal(force_sync);
    if (err != ESP_OK) {
        return err;
    }

    const int64_t now = esp_timer_get_time();
    if (s_journal_bytes >= JOURNAL_COMPACT_BYTES ||
        (s_journal_bytes > 0U &&
         now - s_last_compact_us >= JOURNAL_COMPACT_INTERVAL_US)) {
        return bareiron_storage_compact();
    }
    return ESP_OK;
}

esp_err_t bareiron_storage_compact(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = maybe_sync_journal(true);
    if (err != ESP_OK) {
        return err;
    }
    err = write_base_atomic(block_changes, player_data);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "world compaction failed: %s", esp_err_to_name(err));
        return err;
    }

    close_journal();
    (void)remove(JOURNAL_PATH);
    s_journal_bytes = 0U;
    s_next_sequence = 1U;
    s_unsynced_batches = 0U;
    s_last_compact_us = esp_timer_get_time();

    memcpy(s_shadow_players, player_data, LOGICAL_PLAYER_BYTES);
    sanitize_players((PlayerData *)s_shadow_players);
    memcpy(s_shadow_blocks, block_changes, LOGICAL_BLOCK_BYTES);
    s_dirty_hint = false;
    ESP_LOGI(TAG, "journal compacted into world.bin");
    return ESP_OK;
}

esp_err_t bareiron_storage_read_snapshot(BlockChange *blocks,
                                         PlayerData *players)
{
    if (blocks == NULL || players == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = read_base_snapshot(blocks, players, true);
    if (err == ESP_ERR_NOT_FOUND) {
        return ESP_ERR_NOT_FOUND;
    }
    if (err != ESP_OK) {
        return err;
    }
    err = replay_journal(blocks, players, false, NULL, NULL);
    if (err == ESP_OK) {
        sanitize_players(players);
    }
    return err;
}

esp_err_t bareiron_storage_replace_snapshot(const BlockChange *blocks,
                                            const PlayerData *players)
{
    if (blocks == NULL || players == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = write_base_atomic(blocks, players);
    if (err != ESP_OK) {
        return err;
    }

    close_journal();
    (void)remove(JOURNAL_PATH);
    s_journal_bytes = 0U;
    s_next_sequence = 1U;
    s_unsynced_batches = 0U;

    if (s_initialized) {
        memcpy(block_changes, blocks, LOGICAL_BLOCK_BYTES);
        memcpy(player_data, players, LOGICAL_PLAYER_BYTES);
        sanitize_players(player_data);
        memcpy(s_shadow_blocks, block_changes, LOGICAL_BLOCK_BYTES);
        memcpy(s_shadow_players, player_data, LOGICAL_PLAYER_BYTES);
        s_last_compact_us = esp_timer_get_time();
        s_dirty_hint = false;
    }
    return ESP_OK;
}

esp_err_t bareiron_storage_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    s_shadow_blocks = storage_alloc(LOGICAL_BLOCK_BYTES);
    s_shadow_players = storage_alloc(LOGICAL_PLAYER_BYTES);
    if (s_shadow_blocks == NULL || s_shadow_players == NULL) {
        release_runtime_state();
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = read_base_snapshot(block_changes, player_data, true);
    if (err == ESP_ERR_NOT_FOUND) {
        ESP_LOGI(TAG, "no base world found; creating compact snapshot");
        err = write_base_atomic(block_changes, player_data);
    }
    if (err != ESP_OK) {
        release_runtime_state();
        return err;
    }

    size_t valid_bytes = 0U;
    err = replay_journal(block_changes, player_data, true,
                         &s_next_sequence, &valid_bytes);
    if (err != ESP_OK) {
        release_runtime_state();
        return err;
    }
    s_journal_bytes = valid_bytes;

    memcpy(s_shadow_blocks, block_changes, LOGICAL_BLOCK_BYTES);
    memcpy(s_shadow_players, player_data, LOGICAL_PLAYER_BYTES);
    sanitize_players((PlayerData *)s_shadow_players);

    const int64_t now = esp_timer_get_time();
    s_last_fsync_us = now;
    s_last_compact_us = now;
    s_last_interval_us = get_program_time();
    s_dirty_hint = false;
    s_initialized = true;

    ESP_LOGI(TAG,
             "optimized storage ready: base=%u bytes, journal=%u bytes, "
             "journal page=%u, buffered I/O=%u",
             (unsigned)LOGICAL_TOTAL_BYTES,
             (unsigned)s_journal_bytes,
             (unsigned)BAREIRON_STORAGE_PAGE_SIZE,
             (unsigned)BAREIRON_STORAGE_IO_BUFFER_SIZE);

    if (s_journal_bytes >= JOURNAL_COMPACT_BYTES) {
        return bareiron_storage_compact();
    }
    return ESP_OK;
}

void bareiron_storage_mark_blocks(int from, int to)
{
    (void)from;
    (void)to;
    s_dirty_hint = true;
}

void bareiron_storage_mark_players(void)
{
    s_dirty_hint = true;
}

void bareiron_storage_flush_on_interval(void)
{
    if (!s_initialized) {
        return;
    }
    const int64_t now = get_program_time();
    if (now - s_last_interval_us < DISK_SYNC_INTERVAL) {
        return;
    }
    s_last_interval_us = now;

    const esp_err_t err = bareiron_storage_flush(false);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "journal flush failed: %s", esp_err_to_name(err));
    }
}

size_t bareiron_storage_journal_bytes(void)
{
    if (s_initialized) {
        return s_journal_bytes;
    }
    struct stat information;
    if (stat(JOURNAL_PATH, &information) == 0 && information.st_size > 0) {
        return (size_t)information.st_size;
    }
    return 0U;
}
