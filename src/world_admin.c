#include "world_admin.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "external_world.h"
#include "globals.h"

#define ADMIN_HEADER_SIZE 32U
#define ADMIN_FORMAT_VERSION 1U
#define ADMIN_IO_CHUNK 2048U

#define WORLD_FILE_PATH        "/world/world.bin"
#define WORLD_NEW_PATH         "/world/world.bin.new"
#define WORLD_BACKUP_PATH      "/world/world.bin.bak"
#define PENDING_ACTION_PATH    "/world/.admin-action"
#define WORLD_IMPORT_PATH      "/world/.world-import"
#define PLAYERS_IMPORT_PATH    "/world/.players-import"

static const char *TAG = "world_admin";
static const uint8_t WORLD_MAGIC[8] = {'B', 'R', 'W', 'O', 'R', 'L', 'D', '1'};
static const uint8_t PLAYERS_MAGIC[8] = {'B', 'R', 'P', 'L', 'A', 'Y', 'R', '1'};
static bool s_storage_safe = true;

_Static_assert(MAX_PLAYERS == WORLD_ADMIN_MAX_PLAYERS,
               "web player list must match Bareiron MAX_PLAYERS");

typedef enum {
    PENDING_NONE = 0,
    PENDING_CLEAR_WORLD,
    PENDING_IMPORT_WORLD,
    PENDING_IMPORT_PLAYERS,
} pending_action_t;

static void *admin_alloc(size_t size)
{
    void *memory = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (memory == NULL) {
        memory = malloc(size);
    }
    return memory;
}

static uint32_t read_u32_le(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] |
           ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) |
           ((uint32_t)bytes[3] << 24);
}

static void write_u32_le(uint8_t *bytes, uint32_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
    bytes[2] = (uint8_t)(value >> 16);
    bytes[3] = (uint8_t)(value >> 24);
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t length)
{
    while (length-- > 0) {
        crc ^= *data++;
        for (unsigned bit = 0; bit < 8; ++bit) {
            const uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return crc;
}

static uint32_t crc32_finish(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFU;
}

static uint32_t crc32_buffer(const void *data, size_t length)
{
    return crc32_finish(crc32_update(0xFFFFFFFFU,
                                     (const uint8_t *)data, length));
}

static const uint8_t *dataset_magic(world_admin_dataset_t dataset)
{
    return dataset == WORLD_ADMIN_DATASET_WORLD ? WORLD_MAGIC : PLAYERS_MAGIC;
}

static size_t dataset_payload_size(world_admin_dataset_t dataset)
{
    return dataset == WORLD_ADMIN_DATASET_WORLD
               ? sizeof(block_changes)
               : sizeof(player_data);
}

static size_t dataset_record_size(world_admin_dataset_t dataset)
{
    return dataset == WORLD_ADMIN_DATASET_WORLD
               ? sizeof(BlockChange)
               : sizeof(PlayerData);
}

static size_t dataset_record_count(world_admin_dataset_t dataset)
{
    return dataset == WORLD_ADMIN_DATASET_WORLD
               ? MAX_BLOCK_CHANGES
               : MAX_PLAYERS;
}


static const char *dataset_import_path(world_admin_dataset_t dataset)
{
    return dataset == WORLD_ADMIN_DATASET_WORLD
               ? WORLD_IMPORT_PATH
               : PLAYERS_IMPORT_PATH;
}

static const char *dataset_download_name(world_admin_dataset_t dataset)
{
    return dataset == WORLD_ADMIN_DATASET_WORLD
               ? "bareiron-world-v1.bin"
               : "bareiron-players-v1.bin";
}

static pending_action_t dataset_pending_action(world_admin_dataset_t dataset)
{
    return dataset == WORLD_ADMIN_DATASET_WORLD
               ? PENDING_IMPORT_WORLD
               : PENDING_IMPORT_PLAYERS;
}

static const char *pending_action_name(pending_action_t action)
{
    switch (action) {
        case PENDING_CLEAR_WORLD: return "clear-world";
        case PENDING_IMPORT_WORLD: return "import-world";
        case PENDING_IMPORT_PLAYERS: return "import-players";
        default: return "none";
    }
}

static pending_action_t parse_pending_action(const char *name)
{
    if (strcmp(name, "clear-world") == 0) return PENDING_CLEAR_WORLD;
    if (strcmp(name, "import-world") == 0) return PENDING_IMPORT_WORLD;
    if (strcmp(name, "import-players") == 0) return PENDING_IMPORT_PLAYERS;
    return PENDING_NONE;
}

static esp_err_t sync_file(FILE *file)
{
    if (fflush(file) != 0) {
        return ESP_FAIL;
    }
    const int descriptor = fileno(file);
    if (descriptor >= 0 && fsync(descriptor) != 0) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t write_pending_action(pending_action_t action)
{
    FILE *file = fopen(PENDING_ACTION_PATH, "wb");
    if (file == NULL) {
        ESP_LOGE(TAG, "cannot create pending action: errno=%d", errno);
        return ESP_FAIL;
    }
    const char *name = pending_action_name(action);
    const size_t length = strlen(name);
    const bool written = fwrite(name, 1, length, file) == length;
    const esp_err_t sync_err = written ? sync_file(file) : ESP_FAIL;
    fclose(file);
    return sync_err;
}

static pending_action_t read_pending_action(void)
{
    FILE *file = fopen(PENDING_ACTION_PATH, "rb");
    if (file == NULL) {
        return PENDING_NONE;
    }
    char name[24] = {0};
    const size_t length = fread(name, 1, sizeof(name) - 1U, file);
    fclose(file);
    name[length] = '\0';
    return parse_pending_action(name);
}

static bool file_has_expected_size(const char *path, size_t expected)
{
    struct stat information;
    return stat(path, &information) == 0 &&
           information.st_size == (off_t)expected;
}

static void initialize_blank_blocks(BlockChange *blocks)
{
    memset(blocks, 0, sizeof(block_changes));
    for (size_t index = 0; index < MAX_BLOCK_CHANGES; ++index) {
        blocks[index].block = 0xFFU;
    }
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

static void initialize_blank_players(PlayerData *players)
{
    memset(players, 0, sizeof(player_data));
    sanitize_players(players);
}

static esp_err_t read_current_world(BlockChange *blocks, PlayerData *players)
{
    initialize_blank_blocks(blocks);
    initialize_blank_players(players);

    const size_t expected = sizeof(block_changes) + sizeof(player_data);
    if (!file_has_expected_size(WORLD_FILE_PATH, expected)) {
        return ESP_ERR_NOT_FOUND;
    }

    FILE *file = fopen(WORLD_FILE_PATH, "rb");
    if (file == NULL) {
        return ESP_FAIL;
    }
    const bool blocks_ok =
        fread(blocks, 1, sizeof(block_changes), file) == sizeof(block_changes);
    const bool players_ok =
        fread(players, 1, sizeof(player_data), file) == sizeof(player_data);
    fclose(file);
    if (!blocks_ok || !players_ok) {
        initialize_blank_blocks(blocks);
        initialize_blank_players(players);
        return ESP_ERR_INVALID_SIZE;
    }
    sanitize_players(players);
    return ESP_OK;
}

static esp_err_t read_import_payload(const char *path, void *buffer,
                                     size_t expected_size)
{
    if (!file_has_expected_size(path, expected_size)) {
        return ESP_ERR_INVALID_SIZE;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return ESP_FAIL;
    }
    const bool valid = fread(buffer, 1, expected_size, file) == expected_size;
    fclose(file);
    return valid ? ESP_OK : ESP_FAIL;
}

static esp_err_t replace_world_file(const BlockChange *blocks,
                                    const PlayerData *players)
{
    (void)remove(WORLD_NEW_PATH);
    FILE *file = fopen(WORLD_NEW_PATH, "wb");
    if (file == NULL) {
        ESP_LOGE(TAG, "cannot create replacement world: errno=%d", errno);
        return ESP_FAIL;
    }

    bool valid = fwrite(blocks, 1, sizeof(block_changes), file) ==
                 sizeof(block_changes);
    valid = valid && fwrite(players, 1, sizeof(player_data), file) ==
                       sizeof(player_data);
    const esp_err_t sync_err = valid ? sync_file(file) : ESP_FAIL;
    fclose(file);
    if (sync_err != ESP_OK) {
        (void)remove(WORLD_NEW_PATH);
        return sync_err;
    }

    (void)remove(WORLD_BACKUP_PATH);
    struct stat previous_info;
    const bool previous_exists = stat(WORLD_FILE_PATH, &previous_info) == 0;
    bool had_previous = false;
    if (previous_exists) {
        if (rename(WORLD_FILE_PATH, WORLD_BACKUP_PATH) != 0) {
            ESP_LOGE(TAG, "cannot create world backup: errno=%d", errno);
            (void)remove(WORLD_NEW_PATH);
            return ESP_FAIL;
        }
        had_previous = true;
    }
    if (rename(WORLD_NEW_PATH, WORLD_FILE_PATH) != 0) {
        ESP_LOGE(TAG, "cannot install replacement world: errno=%d", errno);
        if (had_previous) {
            (void)rename(WORLD_BACKUP_PATH, WORLD_FILE_PATH);
        }
        (void)remove(WORLD_NEW_PATH);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t world_admin_apply_pending(void)
{
    s_storage_safe = true;
    const pending_action_t action = read_pending_action();
    if (action == PENDING_NONE) {
        return ESP_OK;
    }

    BlockChange *blocks = admin_alloc(sizeof(block_changes));
    PlayerData *players = admin_alloc(sizeof(player_data));
    if (blocks == NULL || players == NULL) {
        free(blocks);
        free(players);
        s_storage_safe = false;
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = read_current_world(blocks, players);
    if (err != ESP_OK && err != ESP_ERR_NOT_FOUND &&
        err != ESP_ERR_INVALID_SIZE) {
        ESP_LOGE(TAG, "cannot read existing world: %s", esp_err_to_name(err));
        free(blocks);
        free(players);
        s_storage_safe = false;
        return err;
    }

    if (action == PENDING_CLEAR_WORLD) {
        initialize_blank_blocks(blocks);
    } else if (action == PENDING_IMPORT_WORLD) {
        err = read_import_payload(WORLD_IMPORT_PATH, blocks,
                                  sizeof(block_changes));
    } else if (action == PENDING_IMPORT_PLAYERS) {
        err = read_import_payload(PLAYERS_IMPORT_PATH, players,
                                  sizeof(player_data));
        if (err == ESP_OK) {
            sanitize_players(players);
        }
    }

    if (err == ESP_OK || action == PENDING_CLEAR_WORLD) {
        err = replace_world_file(blocks, players);
    }

    free(blocks);
    free(players);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "pending action %s failed: %s",
                 pending_action_name(action), esp_err_to_name(err));
        s_storage_safe = false;
        return err;
    }

    (void)remove(PENDING_ACTION_PATH);
    if (action == PENDING_IMPORT_WORLD) {
        (void)remove(WORLD_IMPORT_PATH);
    } else if (action == PENDING_IMPORT_PLAYERS) {
        (void)remove(PLAYERS_IMPORT_PATH);
    }
    ESP_LOGW(TAG, "applied pending action: %s", pending_action_name(action));
    return ESP_OK;
}

bool world_admin_storage_safe(void)
{
    return s_storage_safe;
}

static bool player_slot_used(const PlayerData *player)
{
    bool has_name = false;
    bool has_uuid = false;
    for (size_t index = 0; index < sizeof(player->name); ++index) {
        if (player->name[index] != '\0') {
            has_name = true;
            break;
        }
    }
    for (size_t index = 0; index < sizeof(player->uuid); ++index) {
        if (player->uuid[index] != 0U) {
            has_uuid = true;
            break;
        }
    }
    return has_name || has_uuid;
}

static void copy_player_name(const PlayerData *player, char *destination,
                             size_t destination_size)
{
    size_t used = 0;
    while (used < sizeof(player->name) && used + 1U < destination_size) {
        const unsigned char value = (unsigned char)player->name[used];
        if (value == 0U) {
            break;
        }
        destination[used] = value >= 32U && value <= 126U ? (char)value : '?';
        ++used;
    }
    destination[used] = '\0';
    if (used == 0 && destination_size > 1U) {
        strcpy(destination, "(未命名)");
    }
}

static void format_uuid(const uint8_t uuid[16], char output[37])
{
    snprintf(output, 37,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
             "%02x%02x%02x%02x%02x%02x",
             uuid[0], uuid[1], uuid[2], uuid[3], uuid[4], uuid[5],
             uuid[6], uuid[7], uuid[8], uuid[9], uuid[10], uuid[11],
             uuid[12], uuid[13], uuid[14], uuid[15]);
}

esp_err_t world_admin_get_status(world_admin_status_t *status)
{
    if (status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(status, 0, sizeof(*status));
    status->volume_ready = external_world_is_ready();
    status->total_block_slots = MAX_BLOCK_CHANGES;

    if (!status->volume_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    (void)esp_vfs_fat_info(external_world_mount_path(),
                           &status->volume_total_bytes,
                           &status->volume_free_bytes);

    struct stat information;
    if (stat(WORLD_FILE_PATH, &information) != 0) {
        return ESP_OK;
    }
    status->world_file_present = true;
    status->world_file_bytes = (uint64_t)information.st_size;

    const size_t expected = sizeof(block_changes) + sizeof(player_data);
    if (information.st_size != (off_t)expected) {
        return ESP_OK;
    }
    status->world_file_valid = true;

    FILE *file = fopen(WORLD_FILE_PATH, "rb");
    if (file == NULL) {
        status->world_file_valid = false;
        return ESP_OK;
    }

    BlockChange block_buffer[64];
    size_t remaining = MAX_BLOCK_CHANGES;
    while (remaining > 0) {
        const size_t wanted = remaining < 64U ? remaining : 64U;
        const size_t read = fread(block_buffer, sizeof(BlockChange), wanted,
                                  file);
        if (read != wanted) {
            status->world_file_valid = false;
            fclose(file);
            return ESP_OK;
        }
        for (size_t index = 0; index < read; ++index) {
            if (block_buffer[index].block != 0xFFU) {
                ++status->used_block_slots;
            }
        }
        remaining -= read;
    }

    PlayerData *players = admin_alloc(sizeof(player_data));
    if (players == NULL) {
        fclose(file);
        return ESP_ERR_NO_MEM;
    }
    const bool players_ok =
        fread(players, 1, sizeof(player_data), file) == sizeof(player_data);
    fclose(file);
    if (!players_ok) {
        free(players);
        status->world_file_valid = false;
        return ESP_OK;
    }

    for (size_t index = 0; index < MAX_PLAYERS; ++index) {
        if (!player_slot_used(&players[index])) {
            continue;
        }
        world_admin_player_summary_t *summary =
            &status->players[status->saved_player_count++];
        summary->slot_index = (uint8_t)index;
        summary->has_username = players[index].name[0] != '\0';
        copy_player_name(&players[index], summary->name, sizeof(summary->name));
        format_uuid(players[index].uuid, summary->uuid);
        summary->x = players[index].x;
        summary->y = players[index].y;
        summary->z = players[index].z;
        summary->health = players[index].health;
        summary->hunger = players[index].hunger;
    }
    free(players);
    return ESP_OK;
}


static esp_err_t send_http_error(httpd_req_t *request,
                                 httpd_err_code_t code,
                                 const char *message)
{
    (void)httpd_resp_send_err(request, code, message);
    return ESP_FAIL;
}

static esp_err_t send_chunk(httpd_req_t *request, const void *data,
                            size_t length)
{
    return httpd_resp_send_chunk(request, (const char *)data, length);
}

static void build_export_header(uint8_t header[ADMIN_HEADER_SIZE],
                                world_admin_dataset_t dataset,
                                uint32_t crc)
{
    memset(header, 0, ADMIN_HEADER_SIZE);
    memcpy(header, dataset_magic(dataset), 8);
    write_u32_le(header + 8, ADMIN_FORMAT_VERSION);
    write_u32_le(header + 12, (uint32_t)dataset_payload_size(dataset));
    write_u32_le(header + 16, (uint32_t)dataset_record_size(dataset));
    write_u32_le(header + 20, (uint32_t)dataset_record_count(dataset));
    write_u32_le(header + 24, crc);
}

static esp_err_t send_world_export(httpd_req_t *request, FILE *file)
{
    uint8_t *world = admin_alloc(sizeof(block_changes));
    if (world == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (fseek(file, 0, SEEK_SET) != 0 ||
        fread(world, 1, sizeof(block_changes), file) != sizeof(block_changes)) {
        free(world);
        return ESP_FAIL;
    }

    const uint32_t crc = crc32_buffer(world, sizeof(block_changes));
    uint8_t header[ADMIN_HEADER_SIZE];
    build_export_header(header, WORLD_ADMIN_DATASET_WORLD, crc);
    esp_err_t err = send_chunk(request, header, sizeof(header));
    if (err == ESP_OK) {
        size_t offset = 0;
        while (offset < sizeof(block_changes)) {
            const size_t remaining = sizeof(block_changes) - offset;
            const size_t length = remaining < ADMIN_IO_CHUNK
                                      ? remaining : ADMIN_IO_CHUNK;
            err = send_chunk(request, world + offset, length);
            if (err != ESP_OK) {
                break;
            }
            offset += length;
        }
    }
    free(world);
    return err;
}

static esp_err_t send_players_export(httpd_req_t *request, FILE *file)
{
    PlayerData *players = admin_alloc(sizeof(player_data));
    if (players == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (fseek(file, (long)sizeof(block_changes), SEEK_SET) != 0 ||
        fread(players, 1, sizeof(player_data), file) != sizeof(player_data)) {
        free(players);
        return ESP_FAIL;
    }
    sanitize_players(players);
    const uint32_t crc = crc32_buffer(players, sizeof(player_data));
    uint8_t header[ADMIN_HEADER_SIZE];
    build_export_header(header, WORLD_ADMIN_DATASET_PLAYERS, crc);
    esp_err_t err = send_chunk(request, header, sizeof(header));
    if (err == ESP_OK) {
        err = send_chunk(request, players, sizeof(player_data));
    }
    free(players);
    return err;
}

esp_err_t world_admin_send_export(httpd_req_t *request,
                                  world_admin_dataset_t dataset)
{
    if (request == NULL || !external_world_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    const size_t expected = sizeof(block_changes) + sizeof(player_data);
    if (!file_has_expected_size(WORLD_FILE_PATH, expected)) {
        return send_http_error(request, HTTPD_404_NOT_FOUND,
                               "world snapshot is unavailable");
    }

    FILE *file = fopen(WORLD_FILE_PATH, "rb");
    if (file == NULL) {
        return send_http_error(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "cannot open world snapshot");
    }

    char disposition[96];
    snprintf(disposition, sizeof(disposition), "attachment; filename=\"%s\"",
             dataset_download_name(dataset));
    httpd_resp_set_type(request, "application/octet-stream");
    httpd_resp_set_hdr(request, "Content-Disposition", disposition);
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");

    esp_err_t err = dataset == WORLD_ADMIN_DATASET_WORLD
                        ? send_world_export(request, file)
                        : send_players_export(request, file);
    fclose(file);
    if (err != ESP_OK) {
        return err;
    }
    return httpd_resp_send_chunk(request, NULL, 0);
}

static esp_err_t recv_exact(httpd_req_t *request, void *buffer, size_t length)
{
    size_t received = 0;
    while (received < length) {
        const int result = httpd_req_recv(request,
                                          (char *)buffer + received,
                                          length - received);
        if (result == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (result <= 0) {
            return ESP_FAIL;
        }
        received += (size_t)result;
    }
    return ESP_OK;
}

static esp_err_t validate_import_header(const uint8_t header[ADMIN_HEADER_SIZE],
                                        world_admin_dataset_t dataset,
                                        uint32_t *expected_crc)
{
    if (memcmp(header, dataset_magic(dataset), 8) != 0 ||
        read_u32_le(header + 8) != ADMIN_FORMAT_VERSION ||
        read_u32_le(header + 12) != dataset_payload_size(dataset) ||
        read_u32_le(header + 16) != dataset_record_size(dataset) ||
        read_u32_le(header + 20) != dataset_record_count(dataset)) {
        return ESP_ERR_INVALID_ARG;
    }
    *expected_crc = read_u32_le(header + 24);
    return ESP_OK;
}

esp_err_t world_admin_receive_import(httpd_req_t *request,
                                     world_admin_dataset_t dataset)
{
    if (request == NULL || !external_world_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    const size_t payload_size = dataset_payload_size(dataset);
    const size_t total_size = ADMIN_HEADER_SIZE + payload_size;
    if (request->content_len != (int)total_size) {
        return send_http_error(request, HTTPD_400_BAD_REQUEST,
                               "wrong import file size");
    }

    uint8_t header[ADMIN_HEADER_SIZE];
    esp_err_t err = recv_exact(request, header, sizeof(header));
    if (err != ESP_OK) {
        return err;
    }
    uint32_t expected_crc = 0;
    err = validate_import_header(header, dataset, &expected_crc);
    if (err != ESP_OK) {
        return send_http_error(request, HTTPD_400_BAD_REQUEST,
                               "incompatible Bareiron export file");
    }

    const char *path = dataset_import_path(dataset);
    (void)remove(path);
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return send_http_error(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "cannot create import staging file");
    }

    uint8_t buffer[ADMIN_IO_CHUNK];
    uint32_t crc = 0xFFFFFFFFU;
    size_t remaining = payload_size;
    while (remaining > 0) {
        const size_t wanted = remaining < sizeof(buffer) ? remaining
                                                         : sizeof(buffer);
        err = recv_exact(request, buffer, wanted);
        if (err != ESP_OK || fwrite(buffer, 1, wanted, file) != wanted) {
            fclose(file);
            (void)remove(path);
            return ESP_FAIL;
        }
        crc = crc32_update(crc, buffer, wanted);
        remaining -= wanted;
    }
    const esp_err_t sync_err = sync_file(file);
    fclose(file);
    if (sync_err != ESP_OK) {
        (void)remove(path);
        return send_http_error(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "cannot commit import staging file");
    }

    crc = crc32_finish(crc);
    if (crc != expected_crc) {
        (void)remove(path);
        return send_http_error(request, HTTPD_400_BAD_REQUEST,
                               "CRC check failed");
    }

    err = write_pending_action(dataset_pending_action(dataset));
    if (err != ESP_OK) {
        (void)remove(path);
        return send_http_error(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "cannot schedule import");
    }
    ESP_LOGW(TAG, "verified and scheduled %s import",
             dataset == WORLD_ADMIN_DATASET_WORLD ? "world" : "players");
    return ESP_OK;
}


esp_err_t world_admin_delete_players(uint16_t slot_mask)
{
    if (!external_world_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (slot_mask == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    BlockChange *blocks = admin_alloc(sizeof(block_changes));
    PlayerData *players = admin_alloc(sizeof(player_data));
    if (blocks == NULL || players == NULL) {
        free(blocks);
        free(players);
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = read_current_world(blocks, players);
    if (err != ESP_OK) {
        free(blocks);
        free(players);
        return err;
    }

    unsigned deleted = 0;
    for (size_t index = 0; index < MAX_PLAYERS; ++index) {
        if ((slot_mask & (uint16_t)(1U << index)) == 0U) {
            continue;
        }
        if (player_slot_used(&players[index])) {
            ++deleted;
        }
        memset(&players[index], 0, sizeof(players[index]));
        players[index].client_fd = -1;
    }
    sanitize_players(players);

    if (deleted == 0U) {
        free(blocks);
        free(players);
        return ESP_ERR_NOT_FOUND;
    }

    err = replace_world_file(blocks, players);
    free(blocks);
    free(players);
    if (err == ESP_OK) {
        ESP_LOGW(TAG, "deleted %u saved player slot(s), mask=0x%04x",
                 deleted, (unsigned)slot_mask);
    }
    return err;
}

esp_err_t world_admin_schedule_clear_world(void)
{
    if (!external_world_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    return write_pending_action(PENDING_CLEAR_WORLD);
}

size_t world_admin_world_payload_size(void)
{
    return sizeof(block_changes);
}

size_t world_admin_players_payload_size(void)
{
    return sizeof(player_data);
}
